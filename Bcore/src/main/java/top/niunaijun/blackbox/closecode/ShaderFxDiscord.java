package top.niunaijun.blackbox.closecode;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

import javax.net.ssl.HttpsURLConnection;

import top.niunaijun.blackbox.utils.Slog;

final class ShaderFxDiscord {
    private static final String TAG = "ShaderFx";
    private static final String API = "https://discord.com/api/v10";
    private static final String PREFS = "shaderfx_discord";
    private static final long POLL_MS = 5000;
    private static final int MAX_RECENT = 20;

    interface Callback<T> {
        void done(T result, String error);
    }

    interface Sink {
        void message(Message message);
    }

    static final class Item {
        final String id, name;

        Item(String id, String name) {
            this.id = id;
            this.name = name;
        }
    }

    static final class Message {
        final String author;
        final List<String> lines;
        final String text;

        Message(String author, List<String> lines) {
            this.author = author;
            this.lines = lines;
            this.text = ShaderFxDiscordFormat.plain(lines);
        }
    }

    private static final Handler sMain = new Handler(Looper.getMainLooper());
    private static final Runnable POLL = ShaderFxDiscord::poll;
    private static Handler sNet;
    private static SharedPreferences sPrefs;
    private static final List<Message> sRecent = new ArrayList<>();
    private static Sink sSink;
    private static volatile boolean sForeground, sPolling;
    private static volatile String sLastId;
    private static volatile String sWatchedChannel;
    private static volatile String sStatus = "";
    private static volatile long sRetryAt;

    private ShaderFxDiscord() {
    }


    static synchronized void init(Context context) {
        if (sPrefs != null) return;
        sPrefs = context.getApplicationContext().getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        HandlerThread t = new HandlerThread("ShaderFxDiscord");
        t.start();
        sNet = new Handler(t.getLooper());
        if (sSink == null) {
            sSink = message -> {
                try {
                    String channel = chatChannel();
                    for (int i = 0; i < message.lines.size(); i++) {
                        ShaderFxNative.chatLine(i == 0 ? "[Discord] " + message.author : "", message.lines.get(i), channel);
                    }
                } catch (Throwable e) {
                    Slog.w(TAG, "game chat bridge unavailable: " + e);
                }
            };
        }
    }

    static boolean hasToken() {
        return !token().isEmpty();
    }

    private static String token() {
        return sPrefs == null ? "" : sPrefs.getString("token", "");
    }

    static void setToken(String token) {
        sPrefs.edit().putString("token", token.trim()).remove("user").apply();
        resetWatch();
    }

    static void logout() {
        sPrefs.edit().clear().apply();
        resetWatch();
        synchronized (sRecent) {
            sRecent.clear();
        }
        sStatus = "";
    }

    static String user() {
        return sPrefs.getString("user", "");
    }

    static boolean enabled() {
        return sPrefs.getBoolean("enabled", true);
    }

    static void setEnabled(boolean on) {
        sPrefs.edit().putBoolean("enabled", on).apply();
        updatePolling();
    }

    static String guildId() {
        return sPrefs.getString("guild_id", "");
    }

    static String guildName() {
        return sPrefs.getString("guild_name", "");
    }

    static String channelId() {
        return sPrefs.getString("channel_id", "");
    }

    static String channelName() {
        return sPrefs.getString("channel_name", "");
    }

    static void setGuild(Item guild) {
        sPrefs.edit().putString("guild_id", guild.id).putString("guild_name", guild.name)
                .remove("channel_id").remove("channel_name").apply();
        resetWatch();
    }

    static void setChannel(Item channel) {
        sPrefs.edit().putString("channel_id", channel.id).putString("channel_name", channel.name).apply();
        resetWatch();
        synchronized (sRecent) {
            sRecent.clear();
        }
        updatePolling();
    }

    static String status() {
        return sStatus;
    }

    static List<Message> recent() {
        synchronized (sRecent) {
            return new ArrayList<>(sRecent);
        }
    }

    static void setSink(Sink sink) {
        sSink = sink;
    }

    static String chatChannel() {
        return sPrefs.getString("chat_channel", "SYSTEM");
    }

    static void setChatChannel(String channel) {
        sPrefs.edit().putString("chat_channel", channel).apply();
    }


    static void verify(Callback<String> callback) {
        request("/users/@me", (json, error) -> {
            if (json == null) {
                callback.done(null, error);
                return;
            }
            try {
                JSONObject me = new JSONObject(json);
                String name = me.optString("global_name", "");
                if (name.isEmpty() || "null".equals(name)) name = me.optString("username", "?");
                sPrefs.edit().putString("user", name).apply();
                callback.done(name, null);
            } catch (Exception e) {
                callback.done(null, "Unexpected reply from Discord");
            }
        });
    }

    static void guilds(Callback<List<Item>> callback) {
        request("/users/@me/guilds", (json, error) -> {
            if (json == null) {
                callback.done(null, error);
                return;
            }
            try {
                JSONArray array = new JSONArray(json);
                List<Item> items = new ArrayList<>();
                for (int i = 0; i < array.length(); i++) {
                    JSONObject g = array.getJSONObject(i);
                    items.add(new Item(g.getString("id"), g.optString("name", "?")));
                }
                callback.done(items, null);
            } catch (Exception e) {
                callback.done(null, "Unexpected reply from Discord");
            }
        });
    }

    static void channels(String guildId, Callback<List<Item>> callback) {
        request("/guilds/" + guildId + "/channels", (json, error) -> {
            if (json == null) {
                callback.done(null, error);
                return;
            }
            try {
                JSONArray array = new JSONArray(json);
                List<JSONObject> text = new ArrayList<>();
                for (int i = 0; i < array.length(); i++) {
                    JSONObject c = array.getJSONObject(i);
                    int type = c.optInt("type", -1);
                    if (type == 0 || type == 5) text.add(c);
                }
                Collections.sort(text, (a, b) -> Integer.compare(a.optInt("position"), b.optInt("position")));
                List<Item> items = new ArrayList<>();
                for (JSONObject c : text) items.add(new Item(c.getString("id"), c.optString("name", "?")));
                callback.done(items, null);
            } catch (Exception e) {
                callback.done(null, "Unexpected reply from Discord");
            }
        });
    }


    static void onGameForeground(Activity activity, boolean foreground) {
        init(activity);
        sForeground = foreground;
        updatePolling();
    }

    private static void resetWatch() {
        sLastId = null;
        sWatchedChannel = null;
        updatePolling();
    }

    private static void updatePolling() {
        if (sNet == null) return;
        boolean want = sForeground && sPrefs != null && enabled() && hasToken() && !channelId().isEmpty();
        if (want == sPolling) return;
        sPolling = want;
        sNet.removeCallbacks(POLL);
        if (want) sNet.post(POLL);
    }

    private static void poll() {
        if (!sPolling) return;
        String channel = channelId();
        long wait = sRetryAt - android.os.SystemClock.uptimeMillis();
        if (wait > 0) {
            sNet.postDelayed(POLL, wait);
            return;
        }
        if (!channel.equals(sWatchedChannel)) {
            sWatchedChannel = channel;
            sLastId = null;
            fetch(channel, "?limit=3");
        } else {
            fetch(channel, sLastId != null ? "?after=" + sLastId + "&limit=50" : "?limit=3");
        }
        if (sPolling) sNet.postDelayed(POLL, POLL_MS);
    }

    private static void fetch(String channel, String query) {
        Result r = call("/channels/" + channel + "/messages" + query);
        if (r.body == null) {
            sStatus = r.error;
            return;
        }
        try {
            JSONArray array = new JSONArray(r.body);
            List<Message> fresh = new ArrayList<>();
            for (int i = array.length() - 1; i >= 0; i--) {
                JSONObject m = array.getJSONObject(i);
                String id = m.getString("id");
                if (sLastId == null || compareIds(id, sLastId) > 0) sLastId = id;
                debugDump(m);
                List<String> lines = ShaderFxDiscordFormat.lines(m);
                if (lines.isEmpty()) continue;
                fresh.add(new Message(authorName(m), lines));
            }
            sStatus = "Watching #" + channelName() + " in " + guildName();
            if (fresh.isEmpty()) return;
            synchronized (sRecent) {
                sRecent.addAll(fresh);
                while (sRecent.size() > MAX_RECENT) sRecent.remove(0);
            }
            sMain.post(() -> {
                Sink sink = sSink;
                if (sink == null) return;
                for (Message m : fresh) sink.message(m);
            });
        } catch (Exception e) {
            sStatus = "Unexpected reply from Discord";
        }
    }

    private static int compareIds(String a, String b) {
        return a.length() != b.length() ? Integer.compare(a.length(), b.length()) : a.compareTo(b);
    }

    private static String authorName(JSONObject m) {
        JSONObject author = m.optJSONObject("author");
        if (author == null) return "?";
        String name = author.optString("global_name", "");
        if (name.isEmpty() || "null".equals(name)) name = author.optString("username", "?");
        return name;
    }

    private static void debugDump(JSONObject m) {
        java.io.File flag = new java.io.File(ShaderFxFiles.DIR, "discord_debug");
        if (!flag.exists()) return;
        try {
            ShaderFxFiles.write(new java.io.File(ShaderFxFiles.DIR, "discord_last_message.json"), m.toString(2));
        } catch (Exception ignored) {
        }
    }


    private static final class Result {
        final String body, error;

        Result(String body, String error) {
            this.body = body;
            this.error = error;
        }
    }

    private static void request(String path, Callback<String> callback) {
        sNet.post(() -> {
            Result r = call(path);
            sMain.post(() -> callback.done(r.body, r.error));
        });
    }

    private static Result call(String path) {
        String token = token();
        if (token.isEmpty()) return new Result(null, "No token saved");
        HttpsURLConnection c = null;
        try {
            c = (HttpsURLConnection) new URL(API + path).openConnection();
            c.setConnectTimeout(10000);
            c.setReadTimeout(10000);
            c.setRequestProperty("Authorization", token);
            c.setRequestProperty("User-Agent", "BlackBoxFX (in-game chat reader)");
            int code = c.getResponseCode();
            if (code == HttpURLConnection.HTTP_OK) return new Result(readAll(c.getInputStream()), null);
            String body = c.getErrorStream() != null ? readAll(c.getErrorStream()) : "";
            if (code == 429) {
                double retry = 5;
                try {
                    retry = new JSONObject(body).optDouble("retry_after", 5);
                } catch (Exception ignored) {
                }
                sRetryAt = android.os.SystemClock.uptimeMillis() + (long) (retry * 1000) + 500;
                return new Result(null, "Discord asked us to slow down, waiting " + Math.round(retry) + " s");
            }
            if (code == 401) return new Result(null, "Discord rejected the token (logged out or changed password?)");
            if (code == 403) return new Result(null, "This account can't read that channel");
            if (code == 404) return new Result(null, "Channel or server not found");
            return new Result(null, "Discord error " + code);
        } catch (IOException e) {
            Slog.w(TAG, "discord request failed: " + e.getClass().getSimpleName());
            return new Result(null, "No connection to Discord");
        } finally {
            if (c != null) c.disconnect();
        }
    }

    private static String readAll(InputStream in) throws IOException {
        try (InputStream s = in) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = s.read(buf)) > 0) out.write(buf, 0, n);
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        }
    }
}
