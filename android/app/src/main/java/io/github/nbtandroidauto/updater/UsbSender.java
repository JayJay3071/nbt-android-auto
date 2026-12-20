package io.github.nbtandroidauto.updater;

import android.hardware.usb.UsbAccessory;
import android.hardware.usb.UsbManager;
import android.os.ParcelFileDescriptor;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/**
 * Talks to the head unit over the USB accessory (src/android_auto/phone/phone_update.c). We send "NBTUPD1 tag" ("none"
 * when nothing is downloaded); then the head unit asks for the release's files with "GET name" (answer: 4-byte
 * big-endian length + bytes, length 0 when we have nothing), tells progress with "MSG text" and ends with
 * "END OK version" or "END ERR text". "PUT name size" + size bytes (a log file the head unit sends) is understood too.
 */
final class UsbSender {
    private static final int CHUNK = 16384;   // the Android accessory driver's transfer size

    /** The release to send, loaded only when the head unit asks for a file. */
    interface Source {
        Payload get() throws IOException;
    }

    static final class Result {
        boolean ok;
        File logs;   // a zip of the logs the head unit sent, or null
    }

    static Result serve(UsbManager usb, UsbAccessory accessory, String tag, Source source, File logDir,
                        Release.Log log) throws IOException {
        ParcelFileDescriptor fd = usb.openAccessory(accessory);
        if (fd == null) throw new IOException("Could not open the USB connection to the head unit");
        log.line("USB opened, saying hello to the car ...");
        try (FileInputStream in = new FileInputStream(fd.getFileDescriptor());
             FileOutputStream out = new FileOutputStream(fd.getFileDescriptor())) {
            return talk(in, out, tag, source, logDir, log);
        } finally {
            fd.close();
        }
    }

    /** the protocol itself, on any pair of streams (host tests feed it what aa_update.c writes) */
    static Result talk(InputStream raw, OutputStream out, String tag, Source source, File logDir, Release.Log log)
            throws IOException {
        Result result = new Result();
        int files = 0;
        {
            Reader in = new Reader(raw);
            out.write(("NBTUPD1 " + (tag == null ? "none" : tag) + "\n").getBytes(StandardCharsets.US_ASCII));
            log.line("Connected to the car, waiting for it ...");
            Payload payload = null;
            while (true) {
                String line = in.line();
                if (line.startsWith("GET ")) {
                    if (payload == null) payload = source.get();
                    if (payload == null) log.line("The car asks for an update, but nothing is downloaded: Download latest first.");
                    send(out, payload == null ? null : payload.files.get(line.substring(4)));
                } else if (line.startsWith("PUT ")) {
                    int sp = line.lastIndexOf(' ');
                    long size = Long.parseLong(line.substring(sp + 1));
                    File f = target(logDir, line.substring(4, sp));
                    if (files++ == 0) log.line("Receiving the car's logs ...");
                    try (OutputStream o = new FileOutputStream(f)) {
                        in.copy(o, size);
                    }
                } else if (line.startsWith("MSG ")) {
                    log.line("Car: " + line.substring(4));
                } else if (line.startsWith("END ")) {
                    result.ok = line.startsWith("END OK");
                    if (line.startsWith("END OK logs")) {
                        result.logs = new File(logDir.getParentFile(), logDir.getName() + ".zip");
                        zip(logDir, result.logs);
                        log.line("Got " + files + " log files: tap Save logs ... to keep them.");
                    } else {
                        log.line(result.ok ? "Done: installed " + line.substring(7).trim()
                                : "The car did not finish: " + line.substring(8).trim());
                    }
                    return result;
                }
            }
        }
    }

    /** logDir/name, refusing names that would leave logDir */
    private static File target(File logDir, String name) throws IOException {
        if (name.isEmpty() || name.startsWith("/") || name.contains("..") || name.contains("\\"))
            throw new IOException("Bad log file name from the car: " + name);
        File f = new File(logDir, name);
        File dir = f.getParentFile();
        if (dir != null && !dir.isDirectory() && !dir.mkdirs()) throw new IOException("Cannot create " + dir);
        return f;
    }

    private static void zip(File dir, File zip) throws IOException {
        try (ZipOutputStream z = new ZipOutputStream(new FileOutputStream(zip))) {
            add(z, dir, "");
        }
    }

    private static void add(ZipOutputStream z, File dir, String prefix) throws IOException {
        File[] list = dir.listFiles();
        if (list == null) return;
        byte[] buf = new byte[CHUNK];
        for (File f : list) {
            if (f.isDirectory()) {
                add(z, f, prefix + f.getName() + "/");
                continue;
            }
            z.putNextEntry(new ZipEntry(prefix + f.getName()));
            try (InputStream i = new FileInputStream(f)) {
                int n;
                while ((n = i.read(buf)) > 0) z.write(buf, 0, n);
            }
            z.closeEntry();
        }
    }

    private static void send(OutputStream out, byte[] data) throws IOException {
        int size = data == null ? 0 : data.length;
        byte[] header = {(byte) (size >>> 24), (byte) (size >>> 16), (byte) (size >>> 8), (byte) size};
        byte[] first = new byte[Math.min(CHUNK, 4 + size)];
        System.arraycopy(header, 0, first, 0, 4);
        int at = first.length - 4;
        if (at > 0) System.arraycopy(data, 0, first, 4, at);
        out.write(first);
        while (at < size) {
            int n = Math.min(CHUNK, size - at);
            out.write(data, at, n);
            at += n;
        }
    }

    /** The head unit's bytes as one stream: text lines and raw file contents, however the USB transfers cut them. */
    private static final class Reader {
        private final InputStream in;
        private final byte[] buf = new byte[CHUNK];
        private int at, have;

        Reader(InputStream in) {
            this.in = in;
        }

        private void fill() throws IOException {
            if (at < have) return;
            int n;
            do n = in.read(buf); while (n == 0);
            if (n < 0) throw new IOException("The head unit closed the connection");
            at = 0;
            have = n;
        }

        String line() throws IOException {
            ByteArrayOutputStream b = new ByteArrayOutputStream();
            while (true) {
                fill();
                while (at < have) {
                    byte c = buf[at++];
                    if (c == '\n') return new String(b.toByteArray(), StandardCharsets.UTF_8).trim();
                    b.write(c);
                }
            }
        }

        void copy(OutputStream o, long size) throws IOException {
            while (size > 0) {
                fill();
                int n = (int) Math.min(size, have - at);
                o.write(buf, at, n);
                at += n;
                size -= n;
            }
        }
    }
}
