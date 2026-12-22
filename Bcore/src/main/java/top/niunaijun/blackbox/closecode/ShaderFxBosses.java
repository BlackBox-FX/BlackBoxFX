package top.niunaijun.blackbox.closecode;

import java.io.File;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Boss timers: which mobs are bosses, and how long each takes to come back. When the game shows one
 * dying near you (WorldFx.cpp watchBossDeaths sends "K|template id"), its timer on the timers panel
 * starts: first the respawn time, then its spawn window.
 *
 * The list is Download/ShaderFx/boss_timers.txt, written with the defaults below the first time.
 * One boss a line:  name: respawn minutes, window minutes: template ids   (# starts a comment)
 * The template ids are the mob ids in Masters Grimoire (Resources/Database/moblist.txt, first column).
 * A boss with no ids never starts by itself: add its ids to the file.
 */
final class ShaderFxBosses {
    static final class Boss {
        String name;
        int seconds;  // respawn time
        int window;   // spawn window after it, seconds
    }

    private static final File FILE = new File(ShaderFxFiles.DIR, "boss_timers.txt");
    private static final Map<Integer, List<Boss>> BY_ID = new HashMap<>();
    private static final Map<String, Long> LAST_KILL = new HashMap<>();
    private static long fileStamp = -1, nextLook;

    private ShaderFxBosses() {
    }

    // Template ids from Masters Grimoire v5.10 (moblist.txt) and the game's own mob_data.txt (v6.17).
    // Names without ids weren't found.
    static final String DEFAULTS =
            "# Boss timers. One boss a line:  name: respawn minutes, window minutes: template ids\n"
            + "# The ids are the first column of Masters Grimoire's Resources/Database/moblist.txt.\n"
            + "# A boss with no ids never starts by itself. Edit this file, then reopen the game.\n"
            + "crom: 5760.0, 1440.0: 200490         # Crom's Hellborne Manikin\n"
            + "dino: 2040.0, 1680.0: 142027         # Dhiothu\n"
            + "bt: 2040.0, 1680.0: 141103 141966    # Bloodthorn the Ravenous\n"
            + "gele: 1920.0, 1680.0: 102982         # Gelebron\n"
            + "prot: 1080.0, 15.0: 103028           # Proteus Prime (18h, Epona timer bot)\n"
            + "necro: 1320.0, 960.0: 100002         # Efnisien the Necromancer\n"
            + "mord: 1200.0, 960.0: 73000           # Mordris\n"
            + "hrung: 1320.0, 960.0: 73708          # Hrungnir\n"
            + "215: 134.1, 5.5: 103025 138495 103023 103024 # Unox Mindrender + PHs\n"
            + "210: 125.5, 5.2: 103022 138494 103020 103021 # Revenant of Anguish + PHs\n"
            + "205: 117.0, 4.8: 103019 138493 103017 103018 # Cragskor + PHs\n"
            + "200: 108.4, 4.5: 103016 138492 103014 103015 # Krothur the Condemned + PHs\n"
            + "195: 99.8, 4.1: 103013 138491 103011 103012 # General Gron + PHs\n"
            + "190: 91.3, 3.8: 103010 138490 103008 103009 # Magister Skath + PHs\n"
            + "185: 82.7, 3.4: 103007 138489 103005 103006 # Ifryn Onyxclaw + PHs\n"
            + "180: 88.5, 3.0: 71872 71873 71874    # King Snorri Bonechewer + PHs\n"
            + "170: 78.5, 3.0: 71869 71870 71871    # Firbolg Champion Sreng + PHs\n"
            + "165: 73.5, 3.0: 71866 71867 71868    # High King Krem-Nor-Borok + PHs\n"
            + "160: 68.5, 3.0: 71863 71864 71865    # High Priest Bor-Ag-Valon + PHs\n"
            + "155: 63.5, 3.0: 71860 71861 71862    # Spider Queen Ulrob + PHs\n"
            + "aggy: 1200.0, 960.0: 70722           # Aggragoth\n"
            + "heliprot: 210.0, 55.0:               # not found\n"
            + "heligele: 210.0, 55.0:               # not found\n"
            + "helimid: 210.0, 55.0:                # not found\n"
            + "helieye: 210.0, 55.0:                # not found\n"
            + "sent: 210.0, 55.0:                   # not found\n"
            + "geist: 210.0, 55.0:                  # not found (only 5*/6* count)\n"
            + "eye: 210.0, 55.0:                    # not found (All-Seeing One shares the \"all\" spawn point, 28.5m)\n"
            + "stonefang: 5.0, 5.5: 70717 70728 70738 70748 70758 70768 70778 70788 # Stonefang + PHs\n"
            + "copp: 15.0, 16.5: 70716 70727 70737 70747 70757 70767 70777 70787 # Coppinger the Cruel + PHs\n"
            + "rockbelly: 15.0, 16.5: 70721 70732 70742 70752 70762 70772 70782 70792 # Rockbelly + PHs\n"
            + "tree: 240.0, 840.0: 150009           # Thymea Banebark (Valley of the Ancients)\n"
            + "doom: 240.0, 840.0: 150008           # Doomsgail (Valley of the Ancients)\n"
            + "riverd: 240.0, 300.0:                # not found\n"
            + "bogg: 30.0, 10.0:                    # not found\n"
            + "gskorp: 30.0, 10.0:                  # not found\n"
            + "gbolg: 30.0, 10.0:                   # not found\n"
            + "gbogg: 30.0, 10.0:                   # not found\n"
            + "gcg: 30.0, 10.0:                     # not found\n"
            + "shivercowl: 20.0, 10.0: 70720 70731 70741 70751 70761 70771 70781 70791 # Shivercowl + PHs\n"
            + "swampie: 33.5, 3.0: 71224 71054 71252 71274 # The Swamp Lord + PHs\n"
            + "woody: 38.5, 3.0: 71226 71052 71253 71275 # Woodcrown the Ancient + PHs\n"
            + "chained: 43.3, 3.0: 71225 71053 71254 71276 # The Chained King + PHs\n"
            + "grom: 48.5, 3.0: 71227 71051 71255 71277 # Grommak the Stonelord + PHs\n"
            + "all: 28.5, 3.0: 71055 71223 71251 71273 # The All-Knowing One + PHs\n"
            + "pyrus: 58.5, 3.0: 71228 71050 71256 71278 # Pyrus the Lavalord + PHs\n"
            + "redbane: 13.5, 34.3: 70714 70725 70735 70745 70755 70765 70775 70785 # Redbane + PHs\n"
            + "bonehead: 7.5, 7.3: 70718 70729 70739 70749 70759 70769 70779 70789 # Bonehead + PHs\n"
            + "shambler: 10.0, 20.0: 73810          # Twisted Shambler\n"
            + "falgren: 18.0, 32.0: 70604 70671 70612 70617 # Falgren + Brutus Bloodbinder + PHs (one spawn point)\n"
            + "goretusk: 7.5, 18.8: 70712 70723 70733 70743 70753 70763 70773 70783 # Goretusk + PHs\n"
            + "rockalanche: 33.3, 0.0: 71033        # The Rockalanche\n"
            + "dominator: 33.3, 0.0: 71034          # The Dominator\n"
            + "larchthroat: 33.3, 0.0: 71029        # Larchthroat\n"
            + "bramblebark: 33.3, 0.0: 71030        # Bramblebark\n"
            + "scion: 33.4, 0.1: 71031              # Scion of the Lost\n"
            + "shrouded: 33.3, 0.0: 71032           # The Shrouded Lord\n"
            + "bubulus: 33.3, 0.0: 71025            # Bubulus the Wrathful\n"
            + "pollyx: 33.3, 0.0: 71026             # Pollyx the Mystical\n"
            + "gribbles: 33.3, 0.0: 71027           # Gribbles the Watchful\n"
            + "splee: 33.3, 0.0: 71028              # Splee the Terrible\n"
            + "morrigan: 50.0, 0.1: 73194           # Priestess of the Morrigan\n"
            + "shimmerspell: 18.0, 32.0: 70669 70602 70614 70619 # Aberrant Shimmerspell + Starspell + PHs (one spawn point)\n"
            + "vileshank: 60.0, 60.0:               # not found (Grak Vileshank 138849 is only 4*)\n"
            + "fellfire: 18.0, 32.0: 70600 70667 70616 70621 # Inferno Fellfire + Charfire + PHs (one spawn point)\n"
            + "chillmist: 18.0, 32.0: 70601 70668 70615 70620 # Sleatskean Chillmist + Crystalmist + PHs (one spawn point)\n"
            + "spirehoof: 18.0, 32.0: 70603 70670 70613 70618 # Spirehoof + Crumblehorn + PHs (one spawn point)\n"
            + "crumblehorn: 18.0, 32.0: # = spirehoof (same spawn point)\n"
            + "crystalmist: 18.0, 32.0: # = chillmist (same spawn point)\n"
            + "brutus: 18.0, 32.0: # = falgren (same spawn point)\n"
            + "syrus: 6.0, 24.0: 70200              # Arch-Disciple Syrus\n"
            + "maluma: 6.0, 24.0: 70199             # Arch-Disciple Malurna\n"
            + "incantation: 6.0, 24.0: 70201        # Incarnation of Donn\n"
            + "shiwer: 30.0, 3.0:                   # not found (Shiverlord is 70186?)\n"
            + "knowing: 30.0, 3.0:                  # not found (The All-Knowing One 71055 is on \"all\")\n"
            + "swampy: 35.0, 4.0:                   # same spawn point as swampie (Swamp King/Lord share it)\n"
            + "wyrm: 117.0, 4.8:                    # = 205 (Cragskor): that line times it\n"
            + "heli: 210.0, 55.0: 138539 138691     # Banebrand Heliant / Imperial (both spots share these ids)\n"
            + "bladewing: 10.5, 26.2: 70713 70724 70734 70744 70754 70764 70774 70784 # Bladewing + PHs (Grimoire time)\n"
            + "spearhorn: 16.5, 41.2: 70715 70726 70736 70746 70756 70766 70776 70786 # Spearhorn + PHs (Grimoire time)\n"
            + "ironscale: 15.0, 16.5: 70719 70730 70740 70750 70760 70770 70780 70790 # Ironscale + PHs (Grimoire time)\n"
            + "atrisal: 24.0, 42.7: 70376           # Atrisal the Invincible (Grimoire time)\n"
            + "glashtyn: 58.5, 3.0: 71857           # Glashtyn Deepscale (Grimoire time)\n"
            + "blackstorm: 10.0, 20.0: 73268        # Captain Blackstorm (Grimoire time)\n"
            + "thanasis: 120.0, 120.0: 141479       # Archlich Thanasis (Grimoire time)\n"
            + "auraxis: 120.0, 120.0: 141480        # High Warlord Auraxis (Grimoire time)\n"
            + "eyeofcrom: 120.0, 120.0: 138374      # Eye of Crom (Grimoire time)\n"
            + "domnall: 1152.0, 576.0: 100250 100251 100252 100253 100254 # Domnall the Exile (Grimoire time)\n"
            + "morgarak: 1152.0, 576.0: 100255 100256 100257 100258 100259 # Mor-Garak the Lizard King (Grimoire time)\n"
            + "kulvasa: 1152.0, 576.0: 100260 100261 100262 100263 100264 # Kul-Vasa the Undefeated (Grimoire time)\n"
            + "fodbgen: 1152.0, 576.0: 100265 100266 100267 100268 100269 # Fodbgen the Despoiler (Grimoire time)\n"
            + "korgan: 50.0, 0.0: 71147 71155 71156 71157 71158 71159 # Korgan Blackstone (Grimoire time)\n"
            + "cassel: 50.0, 0.0: 71148 71161       # Cassel Blackstone (Grimoire time)\n"
            + "leneth: 50.0, 0.0: 71149 71160       # Leneth Blackstone (Grimoire time)\n"
            + "ebroch: 50.0, 0.0: 71151 71162       # Ebroch Blackstone (Grimoire time)\n"
            + "veleron: 50.0, 0.0: 71150            # Veleron Blackstone (Grimoire time)\n"
            + "bradon: 50.0, 20.0: 70362            # Bradon Quickblade (Grimoire time)\n"
            + "curran: 50.0, 20.0: 70363            # Curran Stabscar (Grimoire time)\n"
            + "jerral: 50.0, 20.0: 70364            # Jerral the Hunter (Grimoire time)\n"
            + "klondur: 50.0, 20.0: 70365           # Klondur the Devastator (Grimoire time)\n"
            + "issian: 50.0, 20.0: 70366            # Issian Firecry (Grimoire time)\n"
            + "welwan: 50.0, 20.0: 70367            # Welwan Greywall (Grimoire time)\n"
            + "carlow: 50.0, 20.0: 70368            # Carlow the Killer (Grimoire time)\n"
            + "walter: 50.0, 20.0: 70369            # Walter Notchspire (Grimoire time)\n"
            + "malcolm: 50.0, 20.0: 70370           # Malcolm Blackblade (Grimoire time)\n"
            + "wrolf: 50.0, 20.0: 70371             # Wrolf the Unstoppable (Grimoire time)\n"
            + "vendral: 50.0, 20.0: 70372           # Vendral Farsight (Grimoire time)\n"
            + "malus: 50.0, 20.0: 70373             # Malus the Serpent (Grimoire time)\n"
            + "laird: 50.0, 20.0: 70374             # Laird the Guardian (Grimoire time)\n"
            + "severen: 50.0, 20.0: 70375           # Severen Skystrike (Grimoire time)\n"
            + "faequeen: 24.0, 96.0: 70599          # Fae Queen (Grimoire time)\n"
            + "guzzletusk: 24.0, 96.0: 70598        # Guzzletusk (Grimoire time)\n"
            + "gargant: 960.0, 0.0: 142021          # Gargant the Gladiator (Grimoire time)\n"
            + "# placeholders v2 (placeholder kills restart meteor and Warden boss timers)\n";

    /** Reads the list (again, if the file changed). Writes the defaults if there is no file. */
    private static void load(long now) {
        if (now < nextLook) return;
        nextLook = now + 5000;
        if (!FILE.exists()) {
            try {
                FILE.getParentFile().mkdirs();
                try (java.io.FileOutputStream out = new java.io.FileOutputStream(FILE)) {
                    out.write(DEFAULTS.getBytes(java.nio.charset.StandardCharsets.UTF_8));
                }
            } catch (java.io.IOException | SecurityException ignored) {
                // can't write it: use the defaults from memory
            }
        }
        long stamp = FILE.lastModified();
        if (stamp != fileStamp) {
            upgrade();
            stamp = FILE.lastModified();
        }
        if (stamp == fileStamp && !BY_ID.isEmpty()) return;
        fileStamp = stamp;
        String text = ShaderFxFiles.read(FILE);
        parse(text != null ? text : DEFAULTS);
    }

    // Fixes to the list after the file was first written: name, the ids it had, the ids it gets.
    // Applied once, only to a line that still has the old ids; times and other lines stay.
    private static final String UPGRADE_MARK = "# placeholders v2";
    private static final String[][] PH_UPGRADE = {
            {"stonefang", "70717", "70717 70728 70738 70748 70758 70768 70778 70788"},
            {"copp", "70716", "70716 70727 70737 70747 70757 70767 70777 70787"},
            {"rockbelly", "70721", "70721 70732 70742 70752 70762 70772 70782 70792"},
            {"shivercowl", "70720", "70720 70731 70741 70751 70761 70771 70781 70791"},
            {"redbane", "70714", "70714 70725 70735 70745 70755 70765 70775 70785"},
            {"bonehead", "70718", "70718 70729 70739 70749 70759 70769 70779 70789"},
            {"wyrm", "138834", "", "= 205 (Cragskor)"},  // Darkwyrm Matriarch was wrong: wyrm is Cragskor, on the 205 line
            {"falgren", "70604", "70604 70671 70612 70617"},
            {"brutus", "70671", "", "= falgren (same spawn point)"},
            {"fellfire", "70600", "70600 70667 70616 70621"},
            {"shimmerspell", "70669", "70669 70602 70614 70619"},
            {"chillmist", "70601", "70601 70668 70615 70620"},
            {"crystalmist", "70668", "", "= chillmist (same spawn point)"},
            {"spirehoof", "70603", "70603 70670 70613 70618"},
            {"crumblehorn", "70670", "", "= spirehoof (same spawn point)"},
            {"bladewing", "70713", "70713 70724 70734 70744 70754 70764 70774 70784"},
            {"spearhorn", "70715", "70715 70726 70736 70746 70756 70766 70776 70786"},
            {"ironscale", "70719", "70719 70730 70740 70750 70760 70770 70780 70790"},
            {"goretusk", "70712", "70712 70723 70733 70743 70753 70763 70773 70783"},
    };

    private static void upgrade() {
        String text = ShaderFxFiles.read(FILE);
        if (text == null || text.contains(UPGRADE_MARK)) return;
        StringBuilder out = new StringBuilder();
        for (String line : text.split("\n", -1)) {
            String l = line;
            for (String[] u : PH_UPGRADE) {
                String head = line.trim().toLowerCase(Locale.ROOT);
                if (!head.startsWith(u[0] + ":")) continue;
                int hash = line.indexOf('#');
                String body = hash >= 0 ? line.substring(0, hash) : line;
                String[] parts = body.split(":", -1);
                if (parts.length < 3 || !parts[2].trim().equals(u[1])) continue;  // changed by hand: leave it
                l = parts[0] + ":" + parts[1] + ": " + u[2] + (hash >= 0 || u[2].isEmpty() ? (u[2].isEmpty() ? " # " + u[3] : " " + line.substring(hash)) : "");
            }
            out.append(l).append('\n');
        }
        if (out.length() > 0) out.setLength(out.length() - 1);
        out.append('\n').append(UPGRADE_MARK).append(" (placeholder kills restart meteor and Warden boss timers)\n");
        try (java.io.FileOutputStream o = new java.io.FileOutputStream(FILE)) {
            o.write(out.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8));
        } catch (java.io.IOException | SecurityException ignored) {
            // can't write it: the old list stays
        }
    }

    static void parse(String text) {
        BY_ID.clear();
        for (String line : text.split("\n")) {
            int hash = line.indexOf('#');
            if (hash >= 0) line = line.substring(0, hash);
            String[] parts = line.split(":", -1);
            if (parts.length < 2) continue;
            String[] times = parts[1].split(",");
            if (parts[0].trim().isEmpty() || times.length < 1) continue;
            try {
                Boss b = new Boss();
                b.name = parts[0].trim();
                b.seconds = Math.max(1, Math.round(Float.parseFloat(times[0].trim().replace("m", "")) * 60));
                b.window = times.length > 1 ? Math.max(0, Math.round(Float.parseFloat(times[1].trim().replace("m", "")) * 60)) : 0;
                if (parts.length < 3) continue;
                for (String id : parts[2].trim().split("[\\s,]+")) {
                    if (id.isEmpty()) continue;
                    int tpl = Integer.parseInt(id);
                    List<Boss> list = BY_ID.get(tpl);
                    if (list == null) BY_ID.put(tpl, list = new ArrayList<>());
                    list.add(b);
                }
            } catch (RuntimeException ignored) {
                // a line that doesn't read: skip it
            }
        }
    }

    /** Every template id listed for this boss name (boss_timers.txt), for the roll check. */
    static synchronized List<Integer> idsFor(String name, long now) {
        load(now);
        List<Integer> out = new ArrayList<>();
        for (Map.Entry<Integer, List<Boss>> e : BY_ID.entrySet())
            for (Boss b : e.getValue())
                if (b.name.equalsIgnoreCase(name)) out.add(e.getKey());
        return out;
    }

    /** The boss names this template id belongs to (lower case), or an empty list. */
    static synchronized List<String> namesFor(int template, long now) {
        load(now);
        List<String> out = new ArrayList<>();
        List<Boss> list = BY_ID.get(template);
        if (list != null) for (Boss b : list) out.add(b.name.toLowerCase(Locale.ROOT));
        return out;
    }

    /** The game showed the mob with this template id dying near you. */
    static synchronized void killed(int template, long now) {
        load(now);
        List<Boss> list = BY_ID.get(template);
        if (list == null) return;
        for (Boss b : list) {
            String key = b.name.toLowerCase(Locale.ROOT);
            Long last = LAST_KILL.get(key);
            if (last != null && now - last < 60_000) continue;  // the same kill seen twice (or two copies of it)
            LAST_KILL.put(key, now);
            ShaderFxTimers.bossKilled(b.name, b.seconds, b.window, now);
        }
    }
}
