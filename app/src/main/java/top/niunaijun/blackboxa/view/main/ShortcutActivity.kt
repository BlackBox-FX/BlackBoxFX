package top.niunaijun.blackboxa.view.main

import android.os.Bundle
import androidx.appcompat.app.AppCompatActivity
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import top.niunaijun.blackbox.BlackBoxCore


/**
 * Starts an app inside BlackBox: extras "pkg" and "userId". With "restart" = true the app is
 * stopped first and then started again (used by the game's "Restart now" after HD texture changes).
 */
class ShortcutActivity:AppCompatActivity() {

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val pkg = intent.getStringExtra("pkg")
        val userID = intent.getIntExtra("userId",0)
        val restart = intent.getBooleanExtra("restart", false)

        lifecycleScope.launch {
            if (restart && pkg != null) {
                withContext(Dispatchers.IO) { BlackBoxCore.get().stopPackage(pkg, userID) }
                delay(800)  // let the old game process finish exiting
            }
            BlackBoxCore.get().launchApk(pkg,userID)
            finish()
        }
    }
}
