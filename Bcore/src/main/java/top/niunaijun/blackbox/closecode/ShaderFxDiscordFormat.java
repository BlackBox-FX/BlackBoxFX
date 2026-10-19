package top.niunaijun.blackbox.closecode;

import org.json.JSONArray;
import org.json.JSONObject;

import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

final class ShaderFxDiscordFormat {
    private static final int MAX_LINES = 40;
    private static final String DIM = "#9AA0A6";

    private static final String[] ANSI_FG = {
            "#4F545C", "#DC322F", "#859900", "#B58900", "#268BD2", "#D33682", "#2AA198", "#FFFFFF"};

    private static final Pattern TIMESTAMP = Pattern.compile("<t:(-?\\d+)(?::([tTdDfFR]))?>");
    private static final Pattern CUSTOM_EMOJI = Pattern.compile("<a?(:\\w+:)\\d+>");
    private static final Pattern CHANNEL = Pattern.compile("<#\\d+>");
    private static final Pattern ROLE = Pattern.compile("<@&\\d+>");
    private static final Pattern USER = Pattern.compile("<@!?\\d+>");
    private static final Pattern LINK = Pattern.compile("\\[([^\\]]+)\\]\\((?:<)?https?://[^)\\s]+(?:>)?\\)");
    private static final Pattern ANSI = Pattern.compile("\u001b\\[([0-9;]*)m");

    private ShaderFxDiscordFormat() {
    }

    static List<String> lines(JSONObject m) {
        List<String> out = new ArrayList<>();
        addMarkdown(out, resolve(m, m.optString("content", "")));
        JSONArray attachments = m.optJSONArray("attachments");
        if (attachments != null && attachments.length() > 0) {
            out.add(color(DIM, "[" + attachments.length() + " attachment" + (attachments.length() > 1 ? "s" : "") + "]"));
        }
        JSONArray embeds = m.optJSONArray("embeds");
        for (int i = 0; embeds != null && i < embeds.length(); i++) {
            JSONObject e = embeds.optJSONObject(i);
            if (e != null) addEmbed(out, m, e);
        }
        while (out.size() > MAX_LINES) out.remove(out.size() - 1);
        return out;
    }

    static String plain(List<String> lines) {
        StringBuilder sb = new StringBuilder();
        for (String l : lines) {
            if (sb.length() > 0) sb.append('\n');
            sb.append(l.replaceAll("</?(color|b|i|u|s)(=[^>]*)?>", ""));
        }
        return sb.toString();
    }


    private static void addEmbed(List<String> out, JSONObject m, JSONObject e) {
        String accent = e.has("color") ? String.format(Locale.ROOT, "#%06X", e.optInt("color") & 0xFFFFFF) : null;
        JSONObject author = e.optJSONObject("author");
        if (author != null && !author.optString("name").isEmpty()) {
            out.add(color(DIM, clean(resolve(m, author.optString("name")))));
        }
        String title = e.optString("title", "");
        if (!title.isEmpty()) {
            String t = "<b>" + inline(clean(resolve(m, title))) + "</b>";
            out.add(accent != null ? color(accent, t) : t);
        }
        addMarkdown(out, resolve(m, e.optString("description", "")));
        JSONArray fields = e.optJSONArray("fields");
        for (int i = 0; fields != null && i < fields.length(); i++) {
            JSONObject f = fields.optJSONObject(i);
            if (f == null) continue;
            String name = clean(resolve(m, f.optString("name", ""))).trim();
            if (!name.isEmpty() && !name.equals("​")) {
                String n = "<b>" + inline(name) + "</b>";
                out.add(accent != null ? color(accent, n) : n);
            }
            addMarkdown(out, resolve(m, f.optString("value", "")));
        }
        JSONObject footer = e.optJSONObject("footer");
        if (footer != null && !footer.optString("text").isEmpty()) {
            out.add(color(DIM, inline(clean(resolve(m, footer.optString("text"))))));
        }
    }


    private static String resolve(JSONObject m, String text) {
        if (text == null || text.isEmpty()) return "";
        JSONArray mentions = m.optJSONArray("mentions");
        for (int i = 0; mentions != null && i < mentions.length(); i++) {
            JSONObject u = mentions.optJSONObject(i);
            if (u == null) continue;
            String name = u.optString("global_name", "");
            if (name.isEmpty() || "null".equals(name)) name = u.optString("username", "?");
            String id = u.optString("id");
            text = text.replace("<@" + id + ">", "@" + name).replace("<@!" + id + ">", "@" + name);
        }
        text = USER.matcher(text).replaceAll("@user");
        text = ROLE.matcher(text).replaceAll("@role");
        text = CHANNEL.matcher(text).replaceAll("#channel");
        text = CUSTOM_EMOJI.matcher(text).replaceAll("$1");
        Matcher t = TIMESTAMP.matcher(text);
        StringBuffer sb = new StringBuffer();
        while (t.find()) {
            long seconds = Long.parseLong(t.group(1));
            t.appendReplacement(sb, Matcher.quoteReplacement(timestamp(seconds, t.group(2))));
        }
        t.appendTail(sb);
        return sb.toString();
    }

    private static String timestamp(long seconds, String style) {
        Date date = new Date(seconds * 1000);
        if (style == null) style = "f";
        switch (style) {
            case "R": {
                long diff = seconds - System.currentTimeMillis() / 1000;
                String span = span(Math.abs(diff));
                return diff >= 0 ? "in " + span : span + " ago";
            }
            case "t": return new SimpleDateFormat("HH:mm", Locale.getDefault()).format(date);
            case "T": return new SimpleDateFormat("HH:mm:ss", Locale.getDefault()).format(date);
            case "d": return new SimpleDateFormat("dd/MM/yyyy", Locale.getDefault()).format(date);
            case "D": return new SimpleDateFormat("d MMMM yyyy", Locale.getDefault()).format(date);
            case "F": return new SimpleDateFormat("EEEE, d MMMM yyyy HH:mm", Locale.getDefault()).format(date);
            default: return new SimpleDateFormat("d MMMM yyyy HH:mm", Locale.getDefault()).format(date);
        }
    }

    private static String span(long s) {
        long d = s / 86400, h = (s / 3600) % 24, m = (s / 60) % 60;
        if (d > 0) return d + "d " + h + "h " + m + "m";
        if (h > 0) return h + "h " + m + "m";
        if (m > 0) return m + "m";
        return s + "s";
    }

    private static void addMarkdown(List<String> out, String text) {
        if (text == null || text.trim().isEmpty()) return;
        boolean inCode = false;
        for (String raw : text.split("\n", -1)) {
            String line = raw;
            if (line.trim().startsWith("```")) {
                String rest = line.trim().substring(3);
                boolean closes = inCode;
                inCode = !inCode;
                if (rest.endsWith("```") && rest.length() >= 3) {
                    rest = rest.substring(0, rest.length() - 3);
                    inCode = closes;
                }
                if (rest.matches("[A-Za-z0-9_+-]+")) rest = "";
                if (rest.isEmpty()) continue;
                line = rest;
            }
            if (inCode) {
                String l = ansi(clean(line));
                if (!l.trim().isEmpty()) out.add(l);
                continue;
            }
            String l = clean(line);
            if (l.trim().isEmpty()) continue;
            if (l.startsWith("-# ")) {
                out.add(color(DIM, inline(l.substring(3))));
                continue;
            }
            if (l.matches("#{1,3} .*")) {
                out.add("<b>" + inline(l.replaceFirst("#{1,3} ", "")) + "</b>");
                continue;
            }
            if (l.startsWith("> ")) l = l.substring(2);
            else if (l.equals(">")) continue;
            out.add(ansi(inline(l)));
        }
    }

    private static String inline(String s) {
        s = LINK.matcher(s).replaceAll("$1");
        s = s.replaceAll("`([^`]+)`", "$1");
        s = s.replaceAll("\\*\\*\\*(.+?)\\*\\*\\*", "<b><i>$1</i></b>");
        s = s.replaceAll("\\*\\*(.+?)\\*\\*", "<b>$1</b>");
        s = s.replaceAll("__(.+?)__", "<u>$1</u>");
        s = s.replaceAll("~~(.+?)~~", "<s>$1</s>");
        s = s.replaceAll("(?<![\\w*])\\*(?!\\s)(.+?)(?<!\\s)\\*(?![\\w*])", "<i>$1</i>");
        s = s.replaceAll("(?<!\\w)_(?!\\s)(.+?)(?<!\\s)_(?!\\w)", "<i>$1</i>");
        s = s.replace("\\*", "*").replace("\\_", "_").replace("\\~", "~").replace("\\`", "`");
        return s;
    }

    private static String ansi(String s) {
        Matcher m = ANSI.matcher(s);
        if (!m.find()) return s;
        m.reset();
        StringBuilder sb = new StringBuilder();
        int last = 0;
        boolean colorOpen = false, boldOpen = false, underOpen = false;
        while (m.find()) {
            sb.append(s, last, m.start());
            last = m.end();
            String codes = m.group(1).isEmpty() ? "0" : m.group(1);
            for (String c : codes.split(";")) {
                int code;
                try {
                    code = Integer.parseInt(c);
                } catch (NumberFormatException e) {
                    continue;
                }
                if (code == 0) {
                    if (colorOpen) sb.append("</color>");
                    if (boldOpen) sb.append("</b>");
                    if (underOpen) sb.append("</u>");
                    colorOpen = boldOpen = underOpen = false;
                } else if (code == 1 && !boldOpen) {
                    sb.append("<b>");
                    boldOpen = true;
                } else if (code == 4 && !underOpen) {
                    sb.append("<u>");
                    underOpen = true;
                } else if (code >= 30 && code <= 37) {
                    if (colorOpen) sb.append("</color>");
                    sb.append("<color=").append(ANSI_FG[code - 30]).append('>');
                    colorOpen = true;
                }
            }
        }
        sb.append(s.substring(last));
        if (colorOpen) sb.append("</color>");
        if (boldOpen) sb.append("</b>");
        if (underOpen) sb.append("</u>");
        return sb.toString();
    }

    private static String clean(String s) {
        StringBuilder sb = new StringBuilder(s.length());
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (Character.isHighSurrogate(c) || Character.isLowSurrogate(c)) continue;
            if (c == '️' || c == '︎' || c == '‍') continue;
            if (c == '<') c = '‹';
            else if (c == '>') c = '›';
            else if (c == '\r' || c == '\t') c = ' ';
            sb.append(c);
        }
        return sb.toString().replaceAll(" {2,}", " ").replaceAll("^ +", "");
    }

    private static String color(String hex, String s) {
        return "<color=" + hex + ">" + s + "</color>";
    }
}
