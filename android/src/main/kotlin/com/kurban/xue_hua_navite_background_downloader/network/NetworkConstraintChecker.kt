package com.kurban.xue_hua_navite_background_downloader.network

import android.content.Context
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import android.os.Build

/**
 * Android 网络计费状态检查器。
 *
 * Checks whether an unmetered network is currently available on Android.
 */
internal class NetworkConstraintChecker(
    private val contextProvider: () -> Context,
    private val sdkIntProvider: () -> Int
) {
    /**
     * 检查当前活跃网络是否具备互联网能力且为非计费网络。
     */
    fun isUnmeteredNetworkAvailable(): Boolean {
        val cm = contextProvider().getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager
            ?: return true
        if (sdkIntProvider() >= Build.VERSION_CODES.M) {
            val activeNetwork = cm.activeNetwork ?: return false
            val caps = cm.getNetworkCapabilities(activeNetwork) ?: return false
            return caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET) &&
                caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED)
        }
        return !cm.isActiveNetworkMetered
    }
}
