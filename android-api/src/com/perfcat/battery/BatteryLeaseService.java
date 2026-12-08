package com.perfcat.battery;

import android.app.Service;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Binder;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.SystemClock;

/** Keeps authorized on-demand reads responsive; never samples by timer. */
public final class BatteryLeaseService extends Service {
    private final Handler handler = new Handler();
    private final Runnable lease = new Runnable() { @Override public void run() {
        if (SystemClock.elapsedRealtime()-BatteryProvider.lastRequest>=10000) { stopForeground(STOP_FOREGROUND_REMOVE);stopSelf(); }
        else handler.postDelayed(this,1000);
    }};
    @Override public int onStartCommand(Intent intent,int flags,int id) {
        NotificationManager manager=(NotificationManager)getSystemService(NOTIFICATION_SERVICE);
        manager.createNotificationChannel(new NotificationChannel("battery", "PerfCat 电池采集", NotificationManager.IMPORTANCE_LOW));
        Notification notification=new Notification.Builder(this,"battery").setSmallIcon(android.R.drawable.ic_menu_info_details).setContentTitle("PerfCat 电池 API 已连接").setContentText("按需读取整机电池；连接停止后自动退出").setOngoing(true).build();
        if(Build.VERSION.SDK_INT>=34)startForeground(1,notification,ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        else startForeground(1,notification);
        BatteryProvider.lastRequest=SystemClock.elapsedRealtime();handler.removeCallbacks(lease);handler.postDelayed(lease,1000);return START_NOT_STICKY;
    }
    @Override public void onDestroy(){handler.removeCallbacks(lease);super.onDestroy();}
    @Override public IBinder onBind(Intent intent){return null;}
}
