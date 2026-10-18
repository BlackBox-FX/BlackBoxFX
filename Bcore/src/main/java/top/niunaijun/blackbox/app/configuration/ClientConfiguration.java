// Modified for BlackBox FX (see CHANGES.md).
package top.niunaijun.blackbox.app.configuration;

import java.io.File;


public abstract class ClientConfiguration {

    public boolean isHideRoot() {
        return false;
    }



    public abstract String getHostPackageName();

    public boolean isEnableDaemonService() {
        return true;
    }

    public boolean isEnableLauncherActivity() {
        return true;
    }

    
    public boolean isUseVpnNetwork() {
        return false;
    }

    public boolean isDisableFlagSecure() {
        return false;
    }

    
    public boolean requestInstallPackage(File file, int userId) {
        return false;
    }

    
    // BlackBox FX: automatic/manual log uploads to the upstream developer's server are disabled.
    // Logs never leave the device; null makes BlackBoxCore.sendLogs() a no-op.
    public String getLogSenderChatId() {
        return null;
    }
}
