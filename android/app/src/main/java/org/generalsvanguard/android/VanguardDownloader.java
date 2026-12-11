package org.generalsvanguard.android;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.FilterInputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Base64;
import java.util.List;

/**
 * Fetches the Vanguard data the desktop launcher installs, the same way it does
 * (scripts/build/windows/launcher/gxlaunch.c): the signed manifest from the publisher, its
 * Ed25519 signature checked against the launcher's key, then each data artifact, kept only
 * when its SHA-256 matches the manifest. Only the data tiers are fetched (gxreq_, gxopt_,
 * gxmdl_); the Windows engine and runtime are of no use on Android.
 */
final class VanguardDownloader {
    static final String MANIFEST_URL = "https://dl.wh1ter0se.dev/gxmanifest.txt";
    private static final int MANIFEST_VERSION = 2;
    private static final int MANIFEST_MAX = 4096;
    private static final String[] DATA_PREFIXES = {"gxreq_", "gxopt_", "gxmdl_"};

    /** GX_MANIFEST_PUBKEY in gxlaunch.c (key k1). */
    private static final byte[] PUBLIC_KEY = {
        (byte) 0x28, (byte) 0xc8, (byte) 0xd4, (byte) 0x77, (byte) 0x3c, (byte) 0xef, (byte) 0xa3, (byte) 0x27,
        (byte) 0x45, (byte) 0xc6, (byte) 0x18, (byte) 0x99, (byte) 0xde, (byte) 0x54, (byte) 0x77, (byte) 0x90,
        (byte) 0x65, (byte) 0x23, (byte) 0x66, (byte) 0x68, (byte) 0xdf, (byte) 0x80, (byte) 0xed, (byte) 0x33,
        (byte) 0x1b, (byte) 0xa4, (byte) 0x93, (byte) 0x1e, (byte) 0x80, (byte) 0x26, (byte) 0x20, (byte) 0xc4,
    };

    static final class Artifact {
        final String platform;
        final String name;
        final String hash;
        final long size;

        Artifact(String platform, String name, String hash, long size) {
            this.platform = platform;
            this.name = name;
            this.hash = hash;
            this.size = size;
        }

        String identity() {
            return hash + "-" + size;
        }

        String tier() {
            return name.substring(0, name.indexOf('_'));
        }
    }

    static final class Manifest {
        final long ordinal;
        final String base;
        final List<Artifact> artifacts;
        final String signedDocument;

        Manifest(long ordinal, String base, List<Artifact> artifacts, String signedDocument) {
            this.ordinal = ordinal;
            this.base = base;
            this.artifacts = artifacts;
            this.signedDocument = signedDocument;
        }

        List<Artifact> data() {
            List<Artifact> out = new ArrayList<>();
            for (Artifact a : artifacts) {
                for (String prefix : DATA_PREFIXES) {
                    if (a.name.startsWith(prefix) && a.name.matches("[A-Za-z0-9._-]+\\.zip")) {
                        out.add(a);
                        break;
                    }
                }
            }
            return out;
        }

        String url(Artifact a) {
            if (a.name.contains("://")) {
                return a.name;
            }
            return base.contains("://") ? base + a.name : "https://" + base + a.name;
        }
    }

    interface Progress {
        void update(String name, long done, long total);
    }

    private VanguardDownloader() {}

    static Manifest fetchManifest(int timeoutMs) throws IOException {
        HttpURLConnection http = open(MANIFEST_URL, timeoutMs);
        try (InputStream in = http.getInputStream()) {
            return readManifest(in);
        } finally {
            http.disconnect();
        }
    }

    static Manifest readManifest(InputStream input) throws IOException {
        ByteArrayOutputStream body = new ByteArrayOutputStream();
        byte[] buffer = new byte[1024];
        int n;
        while ((n = input.read(buffer)) != -1) {
            body.write(buffer, 0, n);
            if (body.size() > MANIFEST_MAX) {
                throw new IOException("The Vanguard manifest is too large.");
            }
        }
        return parse(body.toString(StandardCharsets.US_ASCII.name()));
    }

    /** gxlaunch.c parse_manifest: payload|signature, fields split on '|'. */
    static Manifest parse(String document) throws IOException {
        return parse(document, PUBLIC_KEY);
    }

    static Manifest parse(String document, byte[] key) throws IOException {
        String wire = document.trim();
        if (wire.startsWith("GXMANI ")) {
            wire = wire.substring(7);
        }
        int cut = wire.lastIndexOf('|');
        if (cut < 0) {
            throw new IOException("The Vanguard manifest has no signature.");
        }
        String payload = wire.substring(0, cut);
        byte[] signature;
        try {
            signature = Base64.getUrlDecoder().decode(wire.substring(cut + 1));
        } catch (IllegalArgumentException error) {
            throw new IOException("The Vanguard manifest signature is not base64url.");
        }
        if (!Ed25519.verify(key, signature, payload.getBytes(StandardCharsets.US_ASCII))) {
            throw new IOException("The Vanguard manifest signature does not verify.");
        }
        String[] f = payload.split("\\|", -1);
        if (f.length < 7) {
            throw new IOException("The Vanguard manifest has too few fields.");
        }
        if (parseLong(f[0]) != MANIFEST_VERSION) {
            throw new IOException("This app does not understand Vanguard manifest version " + f[0] + ".");
        }
        List<Artifact> artifacts = new ArrayList<>();
        if (!f[6].isEmpty()) {
            for (String item : f[6].split(";")) {
                String[] p = item.split(",", -1);
                if (p.length == 4 && !p[1].contains("/") && !p[1].contains("\\")) {
                    artifacts.add(new Artifact(p[0], p[1], p[2], parseLong(p[3])));
                }
            }
        }
        return new Manifest(parseLong(f[1]), f[5], artifacts, document.trim());
    }

    private static long parseLong(String text) throws IOException {
        try {
            return Long.parseLong(text);
        } catch (NumberFormatException error) {
            throw new IOException("The Vanguard manifest has a malformed number.");
        }
    }

    static void download(Manifest manifest, Artifact artifact, OutputStream output, Progress progress)
            throws IOException {
        HttpURLConnection http = open(manifest.url(artifact), 30000);
        try (InputStream input = http.getInputStream()) {
            VerifiedInput checked = new VerifiedInput(input, artifact, progress);
            byte[] buffer = new byte[1 << 16];
            int n;
            while ((n = checked.read(buffer)) != -1) {
                output.write(buffer, 0, n);
            }
            checked.verify();
        } finally {
            http.disconnect();
        }
    }

    /** Counts and hashes the ZIP as it is downloaded or unpacked. The caller owns the source. */
    static final class VerifiedInput extends FilterInputStream {
        private final Artifact artifact;
        private final byte[] expected;
        private final MessageDigest sha;
        private final Progress progress;
        private long bytes;
        private long lastReport;

        VerifiedInput(InputStream input, Artifact artifact, Progress progress) throws IOException {
            super(input);
            this.artifact = artifact;
            this.progress = progress;
            try {
                expected = Base64.getUrlDecoder().decode(artifact.hash);
                sha = MessageDigest.getInstance("SHA-256");
            } catch (IllegalArgumentException | NoSuchAlgorithmException error) {
                throw new IOException("Invalid hash for " + artifact.name, error);
            }
            if (expected.length == 0 || expected.length > 32 || artifact.size <= 0) {
                throw new IOException("Invalid signed size or hash for " + artifact.name);
            }
        }

        @Override public int read(byte[] buffer, int offset, int length) throws IOException {
            int read = in.read(buffer, offset, length);
            if (read > 0) {
                count(read);
                sha.update(buffer, offset, read);
            }
            return read;
        }

        @Override public int read() throws IOException {
            int value = in.read();
            if (value != -1) {
                count(1);
                sha.update((byte) value);
            }
            return value;
        }

        @Override public void close() {
            // ZipInputStream closes its wrapper before verify() reads the remaining ZIP directory.
        }

        private void count(int amount) throws IOException {
            bytes += amount;
            if (bytes > artifact.size) {
                throw new IOException(artifact.name + " exceeds its signed size.");
            }
            if (bytes - lastReport >= (1 << 20)) {
                progress.update(artifact.name, bytes, artifact.size);
                lastReport = bytes;
            }
        }

        void verify() throws IOException {
            byte[] buffer = new byte[1 << 16];
            while (read(buffer) != -1) {
                // The ZIP reader can stop before the archive's trailing central directory.
            }
            if (bytes != artifact.size || !Arrays.equals(expected, Arrays.copyOf(sha.digest(), expected.length))) {
                throw new IOException(artifact.name + " does not match the signed manifest.");
            }
        }
    }

    private static HttpURLConnection open(String url, int timeoutMs) throws IOException {
        if (!url.startsWith("https://") && !url.startsWith("http://")) {
            throw new IOException("Refusing to download " + url);
        }
        HttpURLConnection http = (HttpURLConnection) new URL(url).openConnection();
        http.setConnectTimeout(timeoutMs);
        http.setReadTimeout(Math.max(timeoutMs, 30000));
        http.setRequestProperty("User-Agent", "GeneralsVanguard-Android/1");
        int status = http.getResponseCode();
        if (status != 200) {
            http.disconnect();
            throw new IOException("HTTP " + status + " for " + url);
        }
        return http;
    }
}
