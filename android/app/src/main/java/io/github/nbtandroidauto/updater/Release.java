package io.github.nbtandroidauto.updater;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/** A release of this repository (public, no login): its Python zip (installer + payload), checked against the release's
 *  SHA256SUMS.txt. Every release so far is a pre-release, so pre-releases count unless switched off in the app. */
final class Release {
    static final String REPO = "JayJay3071/nbt-android-auto";

    /** The Python installer zip: NBT-AndroidAuto-Python-<version>.zip (releases built on a PC) or
     *  NBT-AndroidAuto-Installer-<version>-python.zip (.github/workflows/build.yml) */
    static boolean pythonZip(String name) {
        return name.startsWith("NBT-AndroidAuto-") && name.endsWith(".zip") && name.toLowerCase(java.util.Locale.ROOT).contains("python");
    }

    final String tag;
    final File zip;

    private Release(String tag, File zip) {
        this.tag = tag;
        this.zip = zip;
    }

    /** A release on GitHub: its tag and title. */
    static final class Info {
        final String tag, title, date;

        Info(String tag, String title, String date) {
            this.tag = tag;
            this.title = title;
            this.date = date;
        }
    }

    /** Downloads the newest release with a Python zip (drafts never, pre-releases only if asked) into dir. */
    static Release download(File dir, boolean preReleases, Log log) throws IOException {
        try {
            JSONArray releases = list(log);
            for (int i = 0; i < releases.length(); ++i) {
                JSONObject r = releases.getJSONObject(i);
                if (r.optBoolean("draft") || (!preReleases && r.optBoolean("prerelease"))) continue;
                Release got = fetch(r, dir, log);
                if (got != null) return got;
            }
            throw new IOException("No " + (preReleases ? "" : "full (non pre-) ") + "release with a Python installer zip found on " + REPO);
        } catch (org.json.JSONException e) {
            throw new IOException("GitHub answer not understood: " + e.getMessage(), e);
        }
    }

    /** The releases on GitHub, newest first (to pick an older one). */
    static List<Info> releases(Log log) throws IOException {
        try {
            JSONArray releases = list(log);
            List<Info> out = new ArrayList<>();
            for (int i = 0; i < releases.length(); ++i) {
                JSONObject r = releases.getJSONObject(i);
                if (r.optBoolean("draft")) continue;
                String tag = r.getString("tag_name"), date = r.optString("published_at", "");
                out.add(new Info(tag, r.optString("name", tag), date.length() >= 10 ? date.substring(0, 10) : date));
            }
            return out;
        } catch (org.json.JSONException e) {
            throw new IOException("GitHub answer not understood: " + e.getMessage(), e);
        }
    }

    /** Downloads the release with this tag into dir. */
    static Release downloadTag(File dir, String tag, Log log) throws IOException {
        try {
            JSONObject r = new JSONObject(new String(get("https://api.github.com/repos/" + REPO + "/releases/tags/" + tag, log, false),
                    StandardCharsets.UTF_8));
            Release got = fetch(r, dir, log);
            if (got == null) throw new IOException(tag + " has no Python installer zip");
            return got;
        } catch (org.json.JSONException e) {
            throw new IOException("GitHub answer not understood: " + e.getMessage(), e);
        }
    }

    private static JSONArray list(Log log) throws IOException, org.json.JSONException {
        return new JSONArray(new String(get("https://api.github.com/repos/" + REPO + "/releases?per_page=30", log, false),
                StandardCharsets.UTF_8));
    }

    /** The release's zip, checked against its SHA256SUMS.txt, as dir/release.zip; null if it has no such zip. */
    private static Release fetch(JSONObject r, File dir, Log log) throws IOException, org.json.JSONException {
        String zipUrl = null, zipName = null, sumsUrl = null;
        JSONArray assets = r.getJSONArray("assets");
        for (int k = 0; k < assets.length(); ++k) {
            JSONObject a = assets.getJSONObject(k);
            String name = a.getString("name");
            if (pythonZip(name)) {
                zipName = name;
                zipUrl = a.getString("browser_download_url");
            } else if (name.equals("SHA256SUMS.txt")) {
                sumsUrl = a.getString("browser_download_url");
            }
        }
        if (zipUrl == null || sumsUrl == null) return null;
        String tag = r.getString("tag_name");
        log.line("Release " + tag + ": " + zipName);
        String sums = new String(get(sumsUrl, log, false), StandardCharsets.UTF_8);
        byte[] data = get(zipUrl, log, true);
        String want = null;
        for (String line : sums.split("\n")) {
            String[] parts = line.trim().split("\\s+");
            if (parts.length == 2 && parts[1].replace("*", "").equals(zipName)) want = parts[0].toLowerCase();
        }
        if (want == null || !want.equals(Payload.sha256(data)))
            throw new IOException("Checksum of " + zipName + " does not match SHA256SUMS.txt");
        File out = new File(dir, "release.zip");
        try (FileOutputStream f = new FileOutputStream(out)) { f.write(data); }
        try (FileOutputStream f = new FileOutputStream(new File(dir, "release.tag"))) {
            f.write(tag.getBytes(StandardCharsets.UTF_8));
        }
        log.line("Downloaded and checked: " + data.length / 1024 + " KB");
        return new Release(tag, out);
    }

    /** The release downloaded earlier, or null. */
    static Release cached(File dir) {
        File zip = new File(dir, "release.zip"), tag = new File(dir, "release.tag");
        if (!zip.isFile() || !tag.isFile()) return null;
        try (InputStream in = new java.io.FileInputStream(tag)) {
            return new Release(new String(readAll(in, null, 0), StandardCharsets.UTF_8).trim(), zip);
        } catch (IOException e) {
            return null;
        }
    }

    private static byte[] get(String url, Log log, boolean progress) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setRequestProperty("Accept", url.contains("api.github.com") ? "application/vnd.github+json" : "application/octet-stream");
        c.setRequestProperty("User-Agent", "NbtUpdater");
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        c.setInstanceFollowRedirects(true);
        int code = c.getResponseCode();
        if (code == 403) throw new IOException("HTTP 403: GitHub's limit for requests without a login, try again in an hour");
        if (code != 200) throw new IOException("HTTP " + code + " for " + url);
        try (InputStream in = c.getInputStream()) {
            return readAll(in, progress ? log : null, c.getContentLength());
        } finally {
            c.disconnect();
        }
    }

    static byte[] readAll(InputStream in, Log log, int total) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[65536];
        int n, step = 0;
        while ((n = in.read(buf)) > 0) {
            out.write(buf, 0, n);
            if (log != null && total > 0 && out.size() * 10L / total > step) {
                step = (int) (out.size() * 10L / total);
                log.line("  " + step * 10 + " %");
            }
        }
        return out.toByteArray();
    }

    interface Log {
        void line(String s);
    }
}
