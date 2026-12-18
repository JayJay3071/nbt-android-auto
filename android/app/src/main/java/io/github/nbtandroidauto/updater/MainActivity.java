package io.github.nbtandroidauto.updater;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.hardware.usb.UsbAccessory;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Download a release at home (internet), then in the car: iDrive's CarPlay / Android Auto settings -> Advanced ->
 * Install update from phone. The head unit switches the phone to this app over the USB cable and takes the release
 * from it, into the slot it is not running (src/android_auto/phone/phone_update.c).
 */
public class MainActivity extends Activity {
    private static final String PERMISSION = "io.github.nbtandroidauto.updater.USB_PERMISSION";
    private static final String MODEL = "NbtUpdater";   // nbt_phone_usb's accessory identity (res/xml/accessory_filter.xml)
    private final AtomicBoolean busy = new AtomicBoolean();
    private Button download, other;
    private CheckBox preReleases;
    private TextView log;
    private ScrollView scroll;
    private UsbManager usb;
    private final Handler poll = new Handler(Looper.getMainLooper());
    private boolean resumed, askedPermission, served, waitingShown;

    /**
     * While the app is on screen: look for the car's connection every second. The car asks to open the app, and an
     * app that was already running only comes back to the front (onResume, no new intent), so the connection must be
     * found here too.
     */
    private final Runnable scan = new Runnable() {
        @Override
        public void run() {
            if (!resumed) return;
            UsbAccessory a = carAccessory();
            if (a == null) {
                served = false;          // the car let go: the next connection is a new one
                askedPermission = false;
            } else if (!served && !busy.get()) {
                use(a);
            }
            poll.postDelayed(this, 1000);
        }
    };

    private final BroadcastReceiver permission = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            UsbAccessory a = intent.getParcelableExtra(UsbManager.EXTRA_ACCESSORY);
            if (a != null && intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)) {
                served = true;
                connect(a);
            }
            else line("USB access not allowed: tap OK when Android asks (it asks again if you unplug and retry).");
        }
    };

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        usb = (UsbManager) getSystemService(USB_SERVICE);
        int pad = (int) (12 * getResources().getDisplayMetrics().density);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(pad, pad, pad, pad);

        TextView intro = new TextView(this);
        intro.setText("Updates NBT Android Auto in the car from this phone, over the USB cable.\n"
                + "1. With internet: tap Download latest (or Other release ...).\n"
                + "2. In the car, on iDrive: CarPlay / Android Auto settings -> Advanced -> Install update from phone -> "
                + "Yes, then plug the phone into the USB port. This app opens by itself and sends the update.\n"
                + "3. When it says Done: unplug the phone, then Advanced -> Reboot. The version that ran before stays "
                + "in the other slot (Settings -> About to go back).\n"
                + "Releases: github.com/" + Release.REPO + "/releases");
        root.addView(intro);
        preReleases = new CheckBox(this);
        preReleases.setText("Include pre-releases");
        preReleases.setChecked(getPreferences(MODE_PRIVATE).getBoolean("prereleases", true));
        preReleases.setOnCheckedChangeListener((b, on) ->
                getPreferences(MODE_PRIVATE).edit().putBoolean("prereleases", on).apply());
        root.addView(preReleases);
        download = new Button(this);
        download.setText("Download latest");
        download.setOnClickListener(v -> downloadLatest());
        root.addView(download);
        other = new Button(this);
        other.setText("Other release ...");
        other.setOnClickListener(v -> listReleases());
        root.addView(other);

        scroll = new ScrollView(this);
        log = new TextView(this);
        log.setTextIsSelectable(true);
        log.setTypeface(android.graphics.Typeface.MONOSPACE);
        log.setTextSize(11);
        scroll.addView(log);
        root.addView(scroll, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1));
        setContentView(root);

        IntentFilter filter = new IntentFilter(PERMISSION);
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(permission, filter, Context.RECEIVER_NOT_EXPORTED);
        else registerReceiver(permission, filter);

        enable(true);
        Release r = Release.cached(getFilesDir());
        line(r != null ? "Downloaded: " + r.tag : "Nothing downloaded yet: tap Download latest (with internet).");
        handle(getIntent());
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        poll.removeCallbacks(scan);
        poll.post(scan);
    }

    @Override
    protected void onPause() {
        resumed = false;
        poll.removeCallbacks(scan);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        unregisterReceiver(permission);
        super.onDestroy();
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        handle(intent);
    }

    private UsbAccessory carAccessory() {
        UsbAccessory[] list = usb.getAccessoryList();
        if (list != null) for (UsbAccessory x : list) if (MODEL.equals(x.getModel())) return x;
        return null;
    }

    /** Started by the car (accessory attached), or opened by hand while the car is waiting. */
    private void handle(Intent intent) {
        UsbAccessory a = UsbManager.ACTION_USB_ACCESSORY_ATTACHED.equals(intent.getAction())
                ? intent.getParcelableExtra(UsbManager.EXTRA_ACCESSORY) : null;
        if (a == null) a = carAccessory();
        if (a == null) {
            if (!waitingShown) line("Not connected to the car. On iDrive: Advanced -> Install update from phone -> Yes; "
                    + "this app then connects by itself.");
            waitingShown = true;
            return;
        }
        if (!MODEL.equals(a.getModel())) {
            line("USB: " + a.getManufacturer() + " " + a.getModel() + " is not the car's updater connection");
            return;
        }
        use(a);
    }

    private void use(UsbAccessory a) {
        if (served || busy.get()) return;
        boolean allowed = usb.hasPermission(a);
        if (allowed || !askedPermission)
            line("USB: " + a.getManufacturer() + " " + a.getModel() + ", allowed: " + allowed);
        if (allowed) {
            served = true;
            connect(a);
        } else if (!askedPermission) {
            askedPermission = true;
            line("Asking Android for access to the car's USB connection: tap OK.");
            Intent i = new Intent(PERMISSION).setPackage(getPackageName());
            usb.requestPermission(a, PendingIntent.getBroadcast(this, 0, i,
                    Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0));
        }
    }

    /** The car is connected: it asks for the release's files. */
    private void connect(UsbAccessory a) {
        if (!busy.compareAndSet(false, true)) return;
        enable(false);
        line("--- " + time() + " the car is connected");
        File logs = new File(getCacheDir(), "car-logs");
        new Thread(() -> {
            try {
                Release r = Release.cached(getFilesDir());
                UsbSender.serve(usb, a, r == null ? null : r.tag, () -> {
                    if (r == null) return null;
                    Payload p = Payload.load(r.zip);
                    line("Sending " + r.tag + " (package " + p.version + ") to the car ...");
                    return p;
                }, logs, this::line);
            } catch (IOException | RuntimeException e) {
                line("Error: " + e.getMessage());
            } finally {
                busy.set(false);
                runOnUiThread(() -> enable(true));
            }
        }).start();
    }

    private void downloadLatest() {
        boolean pre = preReleases.isChecked();
        work("Download latest", () -> Release.download(getFilesDir(), pre, this::line));
    }

    /** Every release on GitHub: pick one, it is downloaded (an older one to go back to). */
    private void listReleases() {
        if (!busy.compareAndSet(false, true)) return;
        enable(false);
        line("--- " + time() + " Releases");
        new Thread(() -> {
            try {
                List<Release.Info> list = Release.releases(this::line);
                if (list.isEmpty()) line("No releases on GitHub.");
                else runOnUiThread(() -> pick(list));
            } catch (IOException | RuntimeException e) {
                line("Error: " + e.getMessage());
            } finally {
                busy.set(false);
                runOnUiThread(() -> enable(true));
            }
        }).start();
    }

    private void pick(List<Release.Info> list) {
        String[] items = new String[list.size()];
        for (int i = 0; i < items.length; ++i) items[i] = list.get(i).title + "\n" + list.get(i).date;
        new AlertDialog.Builder(this)
                .setTitle("Release to download")
                .setItems(items, (d, i) -> work("Download " + list.get(i).tag,
                        () -> Release.downloadTag(getFilesDir(), list.get(i).tag, this::line)))
                .setNegativeButton("Cancel", null)
                .show();
    }

    private interface Fetch {
        Release get() throws IOException;
    }

    private void work(String what, Fetch fetch) {
        if (!busy.compareAndSet(false, true)) return;
        enable(false);
        line("--- " + time() + " " + what);
        new Thread(() -> {
            try {
                Release r = fetch.get();
                Payload p = Payload.load(r.zip);
                line("Ready: " + r.tag + " (package " + p.version + "). Now in the car: Advanced -> Install update from phone.");
            } catch (IOException | RuntimeException e) {
                line("Error: " + e.getMessage());
            } finally {
                busy.set(false);
                runOnUiThread(() -> enable(true));
            }
        }).start();
    }

    private void enable(boolean on) {
        download.setEnabled(on);
        other.setEnabled(on);
    }

    private static String time() {
        return new SimpleDateFormat("HH:mm:ss", Locale.ROOT).format(new Date());
    }

    private void line(String s) {
        runOnUiThread(() -> {
            log.append(s + "\n");
            scroll.post(() -> scroll.fullScroll(ScrollView.FOCUS_DOWN));
        });
    }
}
