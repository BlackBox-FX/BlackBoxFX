// Modified for BlackBox FX (see CHANGES.md).
package top.niunaijun.blackbox.fake.provider;

import android.content.Context;
import android.content.pm.ProviderInfo;
import android.net.Uri;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.List;

import top.niunaijun.blackbox.BlackBoxCore;
import top.niunaijun.blackbox.app.BActivityThread;
import top.niunaijun.blackbox.core.NativeCore;
import top.niunaijun.blackbox.utils.Slog;
import top.niunaijun.blackbox.utils.compat.BuildCompat;


public class FileProviderHandler {
    private static final String TAG = "FileProviderHandler";

    public static Uri convertFileUri(Context context, Uri uri) {
        if (BuildCompat.isN()) {
            File file = convertFile(context, uri);
            if (file == null)
                return null;
            return BlackBoxCore.getBStorageManager().getUriForFile(file.getAbsolutePath());
        }
        return uri;
    }

    public static File convertFile(Context context, Uri uri) {
        if (uri == null) {
            return null;
        }
        if ("file".equals(uri.getScheme()) && uri.getPath() != null) {
            File file = new File(uri.getPath());
            if (file.exists()) {
                return file;
            }
            File redirected = NativeCore.redirectPath(file);
            if (redirected != null && redirected.exists()) {
                return redirected;
            }
            return null;
        }
        List<ProviderInfo> providers = BActivityThread.getProviders();
        for (ProviderInfo provider : providers) {
            try {
                File fileForUri = FileProvider.getFileForUri(context, provider.authority, uri);
                if (fileForUri != null && fileForUri.exists()) {
                    return fileForUri;
                }
            } catch (Exception ignored) {
            }
        }
        // Some custom providers simply put the absolute file path in the uri path
        if ("content".equals(uri.getScheme()) && uri.getPath() != null) {
            File direct = new File(uri.getPath());
            if (direct.isFile()) {
                return direct;
            }
        }
        return null;
    }

    /**
     * Copies the content behind a content:// uri (e.g. served by an app's own custom
     * provider, which {@link #convertFile} cannot map to a path) into a temp file.
     */
    public static File copyUriToTempFile(Context context, Uri uri, String suffix) {
        if (context == null || uri == null || !"content".equals(uri.getScheme())) {
            return null;
        }
        File out = new File(context.getCacheDir(), "bb_install_" + System.currentTimeMillis() + suffix);
        try (InputStream in = context.getContentResolver().openInputStream(uri);
             OutputStream os = new FileOutputStream(out)) {
            if (in == null) {
                return null;
            }
            byte[] buffer = new byte[64 * 1024];
            int len;
            while ((len = in.read(buffer)) != -1) {
                os.write(buffer, 0, len);
            }
            return out;
        } catch (Exception e) {
            Slog.w(TAG, "copyUriToTempFile failed for " + uri + ": " + e);
            out.delete();
            return null;
        }
    }
}
