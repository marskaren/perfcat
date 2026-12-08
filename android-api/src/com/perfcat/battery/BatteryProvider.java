package com.perfcat.battery;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.database.Cursor;
import android.net.Uri;
import android.os.BatteryManager;
import android.os.Binder;
import android.os.Bundle;
import android.os.PowerManager;
import android.os.SystemClock;
import org.json.JSONObject;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.InetAddress;
import java.net.SocketTimeoutException;
import java.io.DataInputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;

/** No resident sampler, network, overlay or game instrumentation. Each shell
 * request performs one bounded public-API read and returns raw units. */
public final class BatteryProvider extends ContentProvider {
    private ServerSocket server;
    public static volatile long lastRequest;
    private synchronized int openSocket(final String token) throws Exception {
        if (token == null || !token.matches("[a-f0-9]{32}")) throw new IllegalArgumentException("Invalid lease");
        if (server != null) server.close();
        // Only loopback, random port, one ephemeral capability supplied through
        // the shell-only Binder call. No interface exposed to the Wi-Fi network.
        final ServerSocket endpoint = new ServerSocket(0, 4, InetAddress.getByName("127.0.0.1"));
        endpoint.setSoTimeout(200);server = endpoint;
        lastRequest = SystemClock.elapsedRealtime();
        Thread worker = new Thread(new Runnable() { @Override public void run() {
            try {
                while (!endpoint.isClosed() && SystemClock.elapsedRealtime()-lastRequest < 10000) {
                    try (Socket socket = endpoint.accept()) {
                        socket.setSoTimeout(100);
                        byte[] capability = new byte[32];new DataInputStream(socket.getInputStream()).readFully(capability);
                        if (!MessageDigest.isEqual(capability,token.getBytes(StandardCharsets.US_ASCII))) continue;
                        socket.getOutputStream().write((sample().toString()+"\n").getBytes(StandardCharsets.UTF_8));
                        socket.getOutputStream().flush();lastRequest=SystemClock.elapsedRealtime();
                    } catch (SocketTimeoutException ignored) {} catch (Exception ignored) {}
                }
            } finally { try { endpoint.close(); } catch (Exception ignored) {} }
        }}, "PerfCat-battery-on-demand");worker.setDaemon(true);worker.start();return endpoint.getLocalPort();
    }
    private volatile Intent battery;
    private volatile long broadcastAt;
    private volatile boolean broadcastAgeKnown;
    private final BroadcastReceiver receiver = new BroadcastReceiver() {
        @Override public void onReceive(Context context, Intent intent) {
            battery = intent;
            broadcastAt = SystemClock.elapsedRealtimeNanos();
            broadcastAgeKnown = !isInitialStickyBroadcast();
        }
    };
    @Override public boolean onCreate() {
        Context context = getContext();
        if (context == null) return false;
        battery = context.registerReceiver(receiver, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        return true;
    }
    @Override public Bundle call(String method, String arg, Bundle extras) {
        // ContentProvider.call permission checks differ from query; enforce UID
        // here too. Only the authorized ADB shell may invoke this endpoint.
        final int uid = Binder.getCallingUid();
        if (!BatteryCaller.permitted(uid)) throw new SecurityException("ADB shell required");
        if (!"sample".equals(method) && !"open".equals(method)) throw new IllegalArgumentException("Unsupported method");
        try {
            JSONObject value=sample();if ("open".equals(method)) value.put("port",openSocket(arg));
            Bundle response=new Bundle();response.putString("sample",value.toString());return response;
        } catch (Exception e) { throw new IllegalStateException("Battery API read failed",e); }
    }
    private JSONObject sample() throws Exception {
            JSONObject result = new JSONObject();
            result.put("contract", "perfcat-battery-api-v1");
            result.put("version_code", 1);
            result.put("begin_elapsed_ns", Long.toString(SystemClock.elapsedRealtimeNanos()));
            BatteryManager manager = (BatteryManager)getContext().getSystemService(Context.BATTERY_SERVICE);
            result.put("current_ua", Long.toString(manager.getLongProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW)));
            result.put("current_average_ua", Long.toString(manager.getLongProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_AVERAGE)));
            result.put("charge_uah", Long.toString(manager.getLongProperty(BatteryManager.BATTERY_PROPERTY_CHARGE_COUNTER)));
            result.put("energy_nwh", Long.toString(manager.getLongProperty(BatteryManager.BATTERY_PROPERTY_ENERGY_COUNTER)));
            Intent current = battery;
            if (current != null) {
                result.put("voltage_mv", current.getIntExtra(BatteryManager.EXTRA_VOLTAGE, -1));
                result.put("temperature_deci_c", current.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Integer.MIN_VALUE));
                result.put("plugged", current.getIntExtra(BatteryManager.EXTRA_PLUGGED, -1));
                result.put("broadcast_age_known", broadcastAgeKnown);
                result.put("broadcast_age_ns", Long.toString(Math.max(0, SystemClock.elapsedRealtimeNanos() - broadcastAt)));
            }
            PowerManager power = (PowerManager)getContext().getSystemService(Context.POWER_SERVICE);
            result.put("thermal_status", power.getCurrentThermalStatus());
            result.put("end_elapsed_ns", Long.toString(SystemClock.elapsedRealtimeNanos()));
            return result;
    }
    @Override public Cursor query(Uri uri, String[] projection, String selection, String[] args, String order) { throw new UnsupportedOperationException(); }
    @Override public String getType(Uri uri) { return "application/json"; }
    @Override public Uri insert(Uri uri, ContentValues values) { throw new UnsupportedOperationException(); }
    @Override public int delete(Uri uri, String selection, String[] args) { throw new UnsupportedOperationException(); }
    @Override public int update(Uri uri, ContentValues values, String selection, String[] args) { throw new UnsupportedOperationException(); }
}

final class BatteryCaller {
    static boolean permitted(int uid) { return uid == 2000 || uid == 0; }
}
