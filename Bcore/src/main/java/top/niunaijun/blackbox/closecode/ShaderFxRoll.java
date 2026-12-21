package top.niunaijun.blackbox.closecode;

import java.io.File;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Community page, Epona: the No Roll check for you and nearby players (the server's "No roll gear list").
 *
 * While a boss with roll rules is being fought within your render distance, the game side sends,
 * once a second, every player near you: class, whether a haste elixir is on them, and the item in
 * each gear slot (WorldFx watchRolls). Each item's name and level requirement come once ("XI").
 *
 * Fair to the player, on purpose:
 *  - only what you saw counts: a player out of your render distance is never judged for that time;
 *  - gear follows changes up to engagement. Lock each player's first combat gear so hot swaps
 *    cannot add or remove a verdict; lock weapons separately after their grace period;
 *  - main hand and offhand: only from 30 s after the pull, or after the player showed up if later
 *    (players ride in on speed weapons and put their real ones on when they get there);
 *  - an item the rules can't read (no name yet, no tier word, no level) never counts;
 *  - haste: a gap between elixirs only counts once it is longer than the grace (60 s by default).
 *
 * Rules: Download/ShaderFx/epona_roll_rules.txt, written with the defaults below the first time.
 */
final class ShaderFxRoll {
    private static final File FILE = new File(ShaderFxFiles.DIR, "epona_roll_rules.txt");
    private static final File REPORT = new File(ShaderFxFiles.DIR, "roll_check.txt");
    static final int SLOTS = 15;
    static final String[] SLOT_NAMES = {"Main hand", "Helm", "Chest", "Legs", "Feet", "Offhand", "Gloves", "Charm",
            "Ring", "Ring", "Ring", "Ring", "Bracelet", "Bracelet", "Necklace"};
    private static final long WEAPON_GRACE = 30_000;   // main hand / offhand: players ride in on speed weapons
    private static final long KEEP = 10 * 60_000;      // verdicts stay up this long after the fight, for the rolls
    private static final long LAPSE = 2 * 60_000;      // boss not seen engaged this long (wipe, you left): the fight is over

    private static final String EARLY_RULES =
            "area 155: 10, 324.47 -7.78 1016.71, 35  # Ulrob\n"
            + "area 160: 10, -657.32 71.04 239.9, 35  # Bor-Ag-Valon\n"
            + "area 165: 10, -681.47 78.74 97.43, 35  # Krem-Nor-Borok\n"
            + "area 170: 10, -100.84 -50.88 -110.49, 35  # Sreng\n"
            + "155 160 165 170 | every | empty | Empty slot (every slot must be filled)\n"
            + "155 160 165 170 | main ring bracelet | fishing | Fishing gear\n";
    private static final String NOVELTY_RULE =
            "155 160 165 170 all | every | novelty | Novelty gear\n";

    private static final String RAID_AREAS =
            "area prot: 20, 128.89 -86.49 61.15, 80\n"
            + "area gele: 20, 378.5 -71.37 0, 80\n"
            + "area dino: 2, 197.93 31.96 184.94, 80\n"
            + "area bt: 24, 110.35 -7.72 -54.72, 80\n"
            + "# Auto waits for an idle boss. Zone 0 learns the zone too.\n"
            + "area crom: 0, auto, 80\n"
            + "area tree: 27, auto, 80\n"
            + "area doom: 27, auto, 80\n";

    private static boolean raid(String name) {
        switch (name) {
            case "prot": case "gele": case "dino": case "bt":
            case "crom": case "tree": case "doom": return true;
            default: return false;
        }
    }

    static final String DEFAULTS =
            "# Epona No Roll check (rules v7). Edit this file: the addon reads it again within a few seconds.\n"
            + "# From the Epona \"No roll gear list\" (Sep 8 2021, notes to Feb 2026). Not everything in\n"
            + "# the list is here: only what can be told from an item's name and level for sure.\n"
            + "#\n"
            + "# Bosses are the names in boss_timers.txt. A group names several of them:\n"
            + "group sets180 = 180 185 190 195 200\n"
            + "group sets205 = 205 210 215\n"
            + "group endgame = prot gele dino bt crom tree doom\n"
            + "group all = sets180 sets205 endgame\n"
            + "#\n"
            + "# A rule:   bosses | slots | tests | reason\n"
            + "#  slots: main helm chest legs feet offhand gloves charm ring bracelet necklace, or\n"
            + "#         armour (helm chest legs feet gloves), body (chest legs feet gloves), every\n"
            + "#  tests, all must hold, split by ;\n"
            + "#    empty                nothing in the slot\n"
            + "#    name a, b            the item's name has a or b in it\n"
            + "#    not name a, b        ... has neither\n"
            + "#    below Royal          its tier is lower. Minor Lesser Mystic Greater(+4) Grand(+5) Mighty(+6)\n"
            + "#                         Rare Majestic(+7) Royal(+8) Imperial(+9) Godly(+10). No tier word: no match\n"
            + "#    under Grand          no tier word, or a lower tier (for \"allowed if +5\")\n"
            + "#    level < 180          the game's level requirement is lower\n"
            + "#    armour below 7       its rank on the armour ladder (below) is lower. Higher armour always passes\n"
            + "#    class mage druid     only these classes (\"not class ...\" for the others)\n"
            + "# Gear updates each scan until the pull. Combat swaps do not change the verdict.\n"
            + "# Main hand and offhand lock 30 seconds after the pull or arrival, whichever is later.\n"
            + "# The \"below level\" rules skip tiers the list allows by tier (a Royal Silverweb ring is level 170).\n"
            + "#\n"
            + "# Armour ladder, lowest to highest. A piece takes the highest rank whose name it has in it;\n"
            + "# anything not listed is rank 1 (starter, quest and shop armour). \"Cosmetic\" pieces never count.\n"
            + "armour rank 2: adamant\n"
            + "armour rank 3: astral, lunar, zodiac, cosmic, celestial, obsidian, meteoric   # meteoric\n"
            + "armour rank 3: bloodstrike, greythorn, moonshadow, goldsong, loremantle   # warden (disk fragments)\n"
            + "armour rank 4: frozen\n"
            + "armour rank 5: thaumaturgic\n"
            + "armour rank 6: occult, alchemical, beastbone, wyrmbone\n"
            + "armour rank 7: dragonlord\n"
            + "armour rank 8: exalted, pathwatcher\n"
            + "armour rank 9: doch gul\n"
            + "#\n"
            + "# Spawn areas (sets and raids): while you stand in one, players standing in it are checked\n"
            + "# even before the boss is up. Main hand / offhand still wait for the pull (plus 30 s).\n"
            + "#   area boss: zone, x y z, radius in metres      (spots from Masters Grimoire spawnpoints.txt)\n"
            + "area 180: 10, 18.68 -79.51 -165.6, 35     # King Snorri Bonechewer, Carrowmore Tunnels\n"
            + "area 185: 15, -9.46 23 30.83, 35          # Ifryn Onyxclaw, Bridge of Despair\n"
            + "area 190: 16, 364.65 -81.48 -0.14, 35     # Magister Skath, Infernal Armouries\n"
            + "area 195: 17, 356.95 -81.49 0.27, 35      # General Gron, Alchemical Quarters\n"
            + "area 200: 17, 208.41 -90.48 -107.43, 35   # Krothur the Condemned, Alchemical Quarters\n"
            + "area 205: 18, 363.9 -81.48 0.02, 35       # Cragskor, Summoning Chambers\n"
            + "area 210: 18, 268.4 -86 -131.5, 35        # Revenant of Anguish, Summoning Chambers\n"
            + "area 215: 19, -303.33 -104 131.48, 35     # Unox Mindrender, Forbidden Halls\n"
            + "#\n"
            + EARLY_RULES + NOVELTY_RULE + RAID_AREAS
            + "# Haste:  haste: bosses | classes | seconds of grace between elixirs\n"
            + "haste: endgame | warrior ranger rogue | 60\n"
            + "haste effects: 45 46 55 56 600 601 112 2162 5267 5606 20015\n"
            + "\n"
            + "# every boss\n"
            + "all | main helm chest legs feet offhand gloves charm ring bracelet necklace | empty | Empty slot (every slot must be filled)\n"
            + "all | every | fishing | Fishing gear\n"
            + "all | ring | name critical mastery, scholarly | Critical / scholar ring\n"
            + "all | charm | name growth charm, shrink charm, camouflage charm | Growth / shrink / camo charm\n"
            + "all | charm | name evasion charm | Evasion charm\n"
            + "\n"
            + "# 180-200 bosses\n"
            + "sets180 | ring | name silverweb; below Greater | Silverweb ring below +4\n"
            + "sets180 | ring | level < 100; under Grand | Ring below level 100\n"
            + "sets180 | necklace | level < 100; under Greater | Necklace below level 100\n"
            + "sets180 | bracelet | level < 100; under Godly | Bracelet below level 100\n"
            + "sets180 | charm | level < 100; under Greater | Charm below level 100\n"
            + "sets180 | body | armour below 4 | Armour below Frozen\n"
            + "sets180 | main | level < 120; not name trident, grimoire | Weapon below level 120\n"
            + "sets180 | offhand | level < 100 | Offhand below level 100\n"
            + "\n"
            + "# 205-215 bosses\n"
            + "sets205 | ring | name silverweb; below Grand | Silverweb ring below +5\n"
            + "sets205 | ring | name zealot | Zealot ring\n"
            + "sets205 | ring | level < 150; under Grand; not name reaper, huntsman | Ring below level 150\n"
            + "sets205 | necklace | level < 150; under Mighty | Necklace below level 150\n"
            + "sets205 | bracelet | level < 150; under Mighty | Bracelet below level 150\n"
            + "sets205 | charm | name silverweb; below Grand | Silverweb charm below +5\n"
            + "sets205 | charm | level < 150; under Grand | Charm below level 150\n"
            + "205 210 | body | armour below 6 | Armour below Occult / Alchemical / Bone\n"
            + "sets205 | main | level < 180; not name dragonlord, skull | Weapon below level 180\n"
            + "sets205 | offhand | level < 150 | Offhand below level 150\n"
            + "215 | body | armour below 7; not class mage druid | Unox needs Dragonlord armour or better\n"
            + "215 | body | armour below 6; class mage druid | Unox needs Dragonlord (casters: Occult / Bone) or better\n"
            + "\n"
            + "# end game: prot, gele, dino, bt, mani (crom), valley (tree, doom)\n"
            + "endgame | ring | name silverweb; below Royal | Silverweb ring below +8\n"
            + "endgame | ring | name zealot, eldritch, skyprism | Zealot / eldritch / skyprism ring\n"
            + "endgame | ring necklace charm | name comrak, jalan, galar's, mallach, kron's, cronach | Comrak / Jalan set or lower\n"
            + "endgame | charm | name silverweb; below Royal | Silverweb charm below +8\n"
            + "endgame | bracelet | name eldritch, skyprism, wyrm | Eldritch / skyprism / wyrm bracelet\n"
            + "endgame | necklace | name eldritch, skyprism | Eldritch / skyprism necklace\n"
            + "endgame | ring bracelet necklace charm | level < 180; under Royal; not name wyldshrine, stargem, reaper, huntsman | Below level 180\n"
            + "prot | body | armour below 7; not class mage druid | Prot needs DL armour or better\n"
            + "prot | body | armour below 6; class mage druid | Prot needs DL (casters: Occult / Bone) or better\n"
            + "gele dino bt crom tree doom | body | armour below 8; not class mage druid | Needs EDL armour or better\n"
            + "gele dino bt crom tree doom | body | armour below 6; class mage druid | Needs EDL (casters: Occult / Bone) or better\n"
            + "endgame | offhand | level < 200; not name dragonlord | Offhand below level 200\n"
            + "endgame | offhand | name thaumaturgic | Thaumaturgic offhand\n";

    private static final Map<String, Integer> TIERS = new HashMap<>();

    static {
        String[] words = {"minor", "lesser", "mystic", "greater", "grand", "mighty", "majestic", "royal", "imperial", "godly"};
        for (int i = 0; i < words.length; i++) TIERS.put(words[i], (i + 1) * 10);
        TIERS.put("rare", 65);  // the newer gear: rare, majestic, royal, imperial, godly
    }

    static final class Rule {
        final Set<String> bosses = new HashSet<>();
        final boolean[] slots = new boolean[SLOTS];
        boolean empty, fishing, novelty;
        String[] nameAny, nameNone;
        int below = -1, under = -1, levelBelow = -1, rankBelow = -1;
        Set<String> classes, notClasses;
        String reason = "";
    }

    static final class Item {
        int level = -1, tier = -1, rank = -1;  // rank: armour ladder, 0 = never counts (cosmetic)
        String name = "", lower = "";
    }

    static final class Player {
        String name = "", cls = "";
        long first, last, combatFirst;
        int[] combatGear;
        boolean weaponsLocked, forgiven;
        final int[] slot = new int[SLOTS];
        final long[] since = new long[SLOTS];
        long hasteGap;
        boolean hasteBroken, hasteRule;
        int hasteGrace;
        final List<String> reasons = new ArrayList<>();
    }

    private static final List<Rule> RULES = new ArrayList<>();
    private static final Map<String, Set<String>> GROUPS = new HashMap<>();
    private static final Map<String, Integer> HASTE_GRACE = new HashMap<>();  // boss -> seconds
    private static final Map<String, Set<String>> HASTE_CLASSES = new HashMap<>();
    private static final Set<Integer> HASTE_EFFECTS = new HashSet<>();
    private static final Set<String> RULED = new HashSet<>();  // every boss a rule names
    private static final Map<Integer, Item> ITEMS = new HashMap<>();
    private static final List<String[]> RANKS = new ArrayList<>();  // {rank, name part}
    private static final List<Area> AREAS = new ArrayList<>();

    static final class Area {
        String boss;
        int zone;
        float x, y, z, radius;
        String key;
        boolean learned, auto;
    }
    private static final File SPOTS = new File(ShaderFxFiles.DIR, "roll_spawns.txt");
    private static int engagedTemplate;

    // Timer groups include placeholders. Only six-star variants start a roll fight.
    private static boolean realBoss(String name, int id) {
        switch (name) {
            case "155": return id == 71860;
            case "160": return id == 71863;
            case "165": return id == 71866;
            case "170": return id == 71869;
            case "180": return id == 71872;
            case "185": return id == 103007 || id == 138489;
            case "190": return id == 103010 || id == 138490;
            case "195": return id == 103013 || id == 138491;
            case "200": return id == 103016 || id == 138492;
            case "205": return id == 103019 || id == 138493;
            case "210": return id == 103022 || id == 138494;
            case "215": return id == 103025 || id == 138495;
            default: return true;
        }
    }

    private static boolean validSpot(float x, float y, float z) {
        return Math.abs(x) < 100000 && Math.abs(y) < 100000 && Math.abs(z) < 100000
                && (x != 0 || y != 0 || z != 0);
    }

    // Store the original coordinates as part of the key so manual edits take precedence.
    private static void learn(String name, String[] b) {
        if (b.length < 9) return;
        int zone = parseId(b[5]);
        if (zone <= 0) return;
        for (Area a : AREAS) {
            if (!a.boss.equals(name) || (a.zone != zone && !(a.auto && a.zone == 0))) continue;
            try {
                float x = Float.parseFloat(b[6]), y = Float.parseFloat(b[7]), z = Float.parseFloat(b[8]);
                if (!validSpot(x, y, z)) continue;
                // Keep the center stable while an idle raid boss patrols its spawn.
                if (a.learned && raid(name) && Math.abs(a.y-y) < 15
                        && (a.x-x)*(a.x-x) + (a.z-z)*(a.z-z) <= 100f) continue;
                if (a.learned && Math.abs(a.x-x) < 1 && Math.abs(a.y-y) < 1 && Math.abs(a.z-z) < 1) continue;
                a.zone = zone;
                a.x = x;
                a.y = y;
                a.z = z;
                a.learned = true;
                StringBuilder data = new StringBuilder("# boss zone configured_xyz observed_xyz\n");
                for (Area spot : AREAS) if (spot.learned)
                    data.append(spot.auto ? spot.boss + " auto " + spot.zone : spot.key)
                            .append(' ').append(spot.x).append(' ').append(spot.y)
                            .append(' ').append(spot.z).append('\n');
                File tmp = new File(SPOTS.getPath() + ".tmp");
                try (java.io.FileOutputStream out = new java.io.FileOutputStream(tmp)) {
                    out.write(data.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8));
                }
                if (!tmp.renameTo(SPOTS)) {
                    // Some shared filesystems refuse to rename over an existing cache.
                    try (java.io.FileOutputStream out = new java.io.FileOutputStream(SPOTS)) {
                        out.write(data.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8));
                    } finally {
                        tmp.delete();
                    }
                }
            } catch (NumberFormatException | java.io.IOException | SecurityException ignored) {
                // In-memory positions still work if storage is unavailable.
            }
        }
    }

    private static long fileStamp = -1, nextLook;

    // the fight being judged (or just judged)
    private static String boss, bossLabel = "";
    // After a reset or expiry, unchanged camping gear must not immediately restore a warning.
    private static final Map<String, int[]> clearedGear = new HashMap<>();
    private static String clearedArea;

    static synchronized void resetRollable() {
        if (boss == null) return;
        if (killed) {
            releaseKill();
            return;
        }
        if (engagedAt == 0) rememberClearedGear();
        for (Player p : PLAYERS.values()) {
            if (p.reasons.isEmpty()) continue;
            p.reasons.clear();
            p.forgiven = engagedAt != 0;
        }
    }

    // Both the button and the ten-minute timeout end the entire result, even a clean kill.
    private static void releaseKill() {
        rememberClearedGear();
        PLAYERS.clear();
        boss = null;
        bossLabel = "";
        killed = false;
        engagedTemplate = 0;
        engagedAt = killedAt = lastActive = lastScan = 0;
    }

    private static void rememberClearedGear() {
        clearedArea = boss;
        for (Map.Entry<String, Player> e : PLAYERS.entrySet())
            if (!e.getValue().reasons.isEmpty()) clearedGear.put(e.getKey(), e.getValue().slot.clone());
    }

    private static boolean killed;
    private static long engagedAt, lastActive, killedAt, lastScan;  // engagedAt 0: not pulled yet (at the spawn)
    private static int scanArea = -1;  // XA: the spawn area you're standing in, or -1
    private static final Map<String, Player> PLAYERS = new LinkedHashMap<>();
    // the scan being read: XT, XB.., XG.., XE
    private static final List<String[]> scanBosses = new ArrayList<>(), scanPlayers = new ArrayList<>();

    private ShaderFxRoll() {
    }

    // ---- rules ---------------------------------------------------------------------------------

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
        if (stamp == fileStamp && !RULES.isEmpty()) return;
        String old = ShaderFxFiles.read(FILE);
        if (old != null && (old.startsWith("# Epona No Roll check. Edit this file")
                || old.startsWith("# Epona No Roll check (rules v2)")
                || old.startsWith("# Epona No Roll check (rules v3)")
                || old.startsWith("# Epona No Roll check (rules v4)")
                || old.startsWith("# Epona No Roll check (rules v5)")
                || old.startsWith("# Epona No Roll check (rules v6)"))) {  // older defaults: update, keep the old file
            try {
                File keep = new File(ShaderFxFiles.DIR, "epona_roll_rules.old.txt");
                keep.delete();
                FILE.renameTo(keep);
                try (java.io.FileOutputStream out = new java.io.FileOutputStream(FILE)) {
                    out.write(DEFAULTS.getBytes(java.nio.charset.StandardCharsets.UTF_8));
                }
                stamp = FILE.lastModified();
            } catch (java.io.IOException | SecurityException ignored) {
                // can't: read what is there
            }
        }
        fileStamp = stamp;
        String text = ShaderFxFiles.read(FILE);
        parse(text != null ? text : DEFAULTS);
    }

    private static Set<String> expand(String words) {
        Set<String> out = new HashSet<>();
        for (String w : words.trim().toLowerCase(Locale.ROOT).split("[\\s,]+")) {
            if (w.isEmpty()) continue;
            Set<String> g = GROUPS.get(w);
            if (g != null) out.addAll(g);
            else out.add(w);
        }
        return out;
    }

    private static boolean slotsFor(String words, boolean[] into) {
        boolean any = false;
        for (String w : words.trim().toLowerCase(Locale.ROOT).split("[\\s,]+")) {
            int[] s;
            switch (w) {
                case "main": s = new int[]{0}; break;
                case "helm": s = new int[]{1}; break;
                case "chest": s = new int[]{2}; break;
                case "legs": s = new int[]{3}; break;
                case "feet": s = new int[]{4}; break;
                case "offhand": s = new int[]{5}; break;
                case "gloves": s = new int[]{6}; break;
                case "charm": case "misc": s = new int[]{7}; break;
                case "ring": s = new int[]{8, 9, 10, 11}; break;
                case "bracelet": case "brace": s = new int[]{12, 13}; break;
                case "necklace": case "neck": s = new int[]{14}; break;
                case "armour": case "armor": s = new int[]{1, 2, 3, 4, 6}; break;
                case "body": s = new int[]{2, 3, 4, 6}; break;
                case "every": s = new int[]{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14}; break;
                default: s = new int[0];
            }
            for (int i : s) into[i] = any = true;
        }
        return any;
    }

    private static String[] list(String s) {
        List<String> out = new ArrayList<>();
        for (String w : s.split(",")) {
            w = w.trim().toLowerCase(Locale.ROOT);
            if (!w.isEmpty()) out.add(w);
        }
        return out.toArray(new String[0]);
    }

    static synchronized void parse(String text) {
        // Extend existing v4 files in memory without overwriting personal edits.
        if (text.startsWith("# Epona No Roll check (rules v4)")) {
            StringBuilder additions = new StringBuilder("\n");
            for (String line : EARLY_RULES.split("\n")) {
                if (line.startsWith("area ") && text.contains(line.substring(0, line.indexOf(':') + 1))) continue;
                additions.append(line).append('\n');
            }
            text = text.replace("all | every | name fishing | Fishing gear", "all | every | fishing | Fishing gear")
                    + additions + NOVELTY_RULE;
        }
        // Older installations keep their saved rules and manual area overrides.
        if (text.startsWith("# Epona No Roll check (rules v4)") || text.startsWith("# Epona No Roll check (rules v5)")) {
            StringBuilder defaults = new StringBuilder("\n");
            for (String line : RAID_AREAS.split("\n")) {
                if (!line.startsWith("area ")) continue;
                String prefix = line.substring(0, line.indexOf(':') + 1);
                if (!text.toLowerCase(Locale.ROOT).contains(prefix)) defaults.append(line).append('\n');
            }
            text += defaults;
        }
        RULES.clear();
        GROUPS.clear();
        HASTE_GRACE.clear();
        HASTE_CLASSES.clear();
        HASTE_EFFECTS.clear();
        RULED.clear();
        RANKS.clear();
        AREAS.clear();
        String saved = ShaderFxFiles.read(SPOTS);
        String[] spots = saved == null ? new String[0] : saved.split("\n");
        for (String raw : text.split("\n")) {
            String line = raw;
            int hash = line.indexOf('#');
            if (hash >= 0) line = line.substring(0, hash);
            line = line.trim();
            if (line.isEmpty()) continue;
            String low = line.toLowerCase(Locale.ROOT);
            try {
                if (low.startsWith("area ")) {  // area boss: zone, x y z, radius
                    int colon = line.indexOf(':');
                    if (colon < 0) continue;
                    String[] q = line.substring(colon + 1).split(",");
                    String[] xyz = q[1].trim().split("\\s+");
                    Area a = new Area();
                    a.boss = line.substring(5, colon).trim().toLowerCase(Locale.ROOT);
                    a.zone = Integer.parseInt(q[0].trim());
                    a.auto = raid(a.boss) && q[1].trim().equalsIgnoreCase("auto");
                    a.radius = q.length > 2 ? Float.parseFloat(q[2].trim()) : (raid(a.boss) ? 80f : 35f);
                    if (!(a.radius > 0) || a.zone < 0) continue;
                    if (a.auto) {
                        a.key = a.boss + " auto";
                    } else {
                        a.x = Float.parseFloat(xyz[0]);
                        a.y = Float.parseFloat(xyz[1]);
                        a.z = Float.parseFloat(xyz[2]);
                        a.key = a.boss + " " + a.zone + " " + a.x + " " + a.y + " " + a.z;
                    }
                    AREAS.add(a);
                    for (String spot : spots) {
                        if (!spot.startsWith(a.key + " ")) continue;
                        String[] p = spot.split(" ");
                        int start = a.auto ? 3 : 5;
                        if (p.length != start + 3) continue;
                        int zone = a.auto ? parseId(p[2]) : a.zone;
                        if (zone <= 0 || (a.zone != 0 && a.zone != zone)) continue;
                        float x = Float.parseFloat(p[start]), y = Float.parseFloat(p[start+1]), z = Float.parseFloat(p[start+2]);
                        if (!validSpot(x, y, z)) continue;
                        a.zone = zone;
                        a.x = x;
                        a.y = y;
                        a.z = z;
                        a.learned = true;
                    }
                } else if (low.startsWith("armour rank ")) {
                    int colon = line.indexOf(':');
                    if (colon < 0) continue;
                    String rank = line.substring(12, colon).trim();
                    Integer.parseInt(rank);
                    for (String part : list(line.substring(colon + 1))) RANKS.add(new String[]{rank, part});
                } else if (low.startsWith("group ")) {
                    int eq = line.indexOf('=');
                    if (eq < 0) continue;
                    GROUPS.put(line.substring(6, eq).trim().toLowerCase(Locale.ROOT), expand(line.substring(eq + 1)));
                } else if (low.startsWith("haste effects:")) {
                    for (String id : line.substring(14).trim().split("[\\s,]+"))
                        if (!id.isEmpty()) HASTE_EFFECTS.add(Integer.parseInt(id));
                } else if (low.startsWith("haste:")) {
                    String[] p = line.substring(6).split("\\|");
                    if (p.length < 2) continue;
                    int grace = p.length > 2 ? Integer.parseInt(p[2].trim()) : 60;
                    for (String b : expand(p[0])) {
                        HASTE_GRACE.put(b, Math.max(10, grace));
                        HASTE_CLASSES.put(b, expand(p[1]));
                        RULED.add(b);
                    }
                } else {
                    String[] p = line.split("\\|");
                    if (p.length < 4) continue;
                    Rule r = new Rule();
                    r.bosses.addAll(expand(p[0]));
                    if (r.bosses.isEmpty() || !slotsFor(p[1], r.slots)) continue;
                    boolean ok = true;
                    for (String t : p[2].split(";")) {
                        t = t.trim();
                        String tl = t.toLowerCase(Locale.ROOT);
                        if (tl.isEmpty()) continue;
                        if (tl.equals("empty")) r.empty = true;
                        else if (tl.equals("fishing")) r.fishing = true;
                        else if (tl.equals("novelty")) r.novelty = true;
                        else if (tl.startsWith("not name ")) r.nameNone = list(t.substring(9));
                        else if (tl.startsWith("name ")) r.nameAny = list(t.substring(5));
                        else if (tl.startsWith("below ")) r.below = tierOf(tl.substring(6).trim());
                        else if (tl.startsWith("under ")) r.under = tierOf(tl.substring(6).trim());
                        else if (tl.startsWith("level <")) r.levelBelow = Integer.parseInt(tl.substring(7).trim());
                        else if (tl.startsWith("armour below ")) r.rankBelow = Integer.parseInt(tl.substring(13).trim());
                        else if (tl.startsWith("not class ")) r.notClasses = expand(tl.substring(10));
                        else if (tl.startsWith("class ")) r.classes = expand(tl.substring(6));
                        else ok = false;  // a test we don't know: drop the rule rather than guess
                    }
                    if (!ok || (r.below == -2 || r.under == -2)) continue;
                    r.reason = p[3].trim();
                    RULES.add(r);
                    RULED.addAll(r.bosses);
                }
            } catch (RuntimeException ignored) {
                // a line that doesn't read: skip it
            }
        }
    }

    private static int tierOf(String word) {
        Integer t = TIERS.get(word.toLowerCase(Locale.ROOT));
        return t != null ? t : -2;
    }

    /** What the game side should watch: "B <boss ids>\nH <haste effect ids>\n", or "" for nothing. */
    static synchronized String watchSpec(long now) {
        load(now);
        StringBuilder b = new StringBuilder("B");
        Set<Integer> seen = new HashSet<>();
        StringBuilder raids = new StringBuilder("\nR");
        for (String name : RULED)
            for (int id : ShaderFxBosses.idsFor(name, now))
                if (seen.add(id)) {
                    b.append(' ').append(id);
                    if (raid(name)) raids.append(' ').append(id);
                }
        if (seen.isEmpty()) return "";
        b.append(raids).append("\nH");
        for (int id : HASTE_EFFECTS) b.append(' ').append(id);
        b.append('\n');
        for (int i = 0; i < AREAS.size(); i++) {  // A <area #> <zone> <x> <y> <z> <radius> <raid>
            Area a = AREAS.get(i);
            if (!RULED.contains(a.boss) || (a.auto && !a.learned)) continue;
            b.append("A ").append(i).append(' ').append(a.zone).append(' ').append(a.x).append(' ').append(a.y)
                    .append(' ').append(a.z).append(' ').append(a.radius).append(raid(a.boss) ? " 1" : " 0").append('\n');
        }
        return b.toString();
    }

    // ---- what the game side saw ----------------------------------------------------------------

    /** One "X.." line of the addons snapshot. */
    static synchronized void line(String[] f, long now) {
        switch (f[0]) {
            case "XI": {  // id|level|name: an item we hadn't seen
                if (f.length < 4) return;
                Item it = new Item();
                it.level = Integer.parseInt(f[2]);
                it.name = f[3].trim().replaceAll("\\s+", " ");
                it.lower = it.name.toLowerCase(Locale.ROOT);
                int sp = it.lower.indexOf(' ');
                Integer t = TIERS.get(sp > 0 ? it.lower.substring(0, sp) : it.lower);
                it.tier = t != null ? t : -1;
                ITEMS.put(Integer.parseInt(f[1]), it);
                break;
            }
            case "XT":
                scanArea = -1;
                scanBosses.clear();
                scanPlayers.clear();
                break;
            case "XB":
                if (f.length >= 5) scanBosses.add(f);
                break;
            case "XA":
                if (f.length >= 2) scanArea = parseId(f[1]);
                break;
            case "XG":  // class|haste|slot ids|in your area|name
                if (f.length >= 6) scanPlayers.add(f);
                break;
            case "XE":
                scan(now);
                break;
            default:
        }
    }

    private static void scan(long now) {
        load(now);
        String found = null;
        int template = 0;
        boolean dead = false;
        for (String[] b : scanBosses) {
            int tpl = Integer.parseInt(b[1]), hp = Integer.parseInt(b[2]), max = Integer.parseInt(b[3]);
            boolean fight = hp > 0 && ("1".equals(b[4]) || hp < max);
            for (String name : ShaderFxBosses.namesFor(tpl, now)) {
                if (!RULED.contains(name)) continue;
                if (hp > 0 && hp == max && "0".equals(b[4])) learn(name, b);
                if (!realBoss(name, tpl)) continue;
                if (tpl == engagedTemplate && name.equals(boss) && hp <= 0 && now - lastActive <= LAPSE)
                    dead = true;
                if (fight && (found == null || tpl == engagedTemplate)) {
                    found = name;
                    template = tpl;
                }
            }
        }
        boolean engaged = found != null;
        // Spawn learning may continue, but no encounter can replace the frozen roster.
        if (killed) {
            if (now - killedAt < KEEP) return;
            releaseKill();
        }
        long dt = lastScan > 0 ? Math.min(3000, Math.max(0, now - lastScan)) : 0;
        lastScan = now;
        if (dead && boss != null) {  // freeze the last live verdicts
            killed = true;
            killedAt = now;
            writeReport(now);
            return;
        }
        // what is being judged: the boss being fought, else the spawn area you stand in (sets and raids)
        Area current = scanArea >= 0 && scanArea < AREAS.size() ? AREAS.get(scanArea) : null;
        String area = current != null && (!current.auto || current.learned) ? current.boss : null;
        String active = engaged ? found : area;
        if (clearedArea != null && (engaged || !clearedArea.equals(area))) {
            clearedGear.clear();
            clearedArea = null;
        }
        if (!engaged && engagedAt != 0 && now - lastActive <= LAPSE) {
            // Keep tracking a temporarily missing boss, but never age weapon checks while camping.
            if (!boss.equals(area)) return;
            for (String[] b : scanBosses)
                if (parseId(b[1]) == engagedTemplate && parseId(b[2]) > 0) {
                    engagedAt = 0;  // reset to idle after a wipe
                    engagedTemplate = 0;
                    PLAYERS.clear();
                    break;
                }
            if (engagedAt != 0) return;
        }
        if (active == null || !RULED.contains(active)) return;
        if (boss == null || !boss.equals(active) || now - lastActive > LAPSE) {
            boss = active;  // a new session (camping the spawn, or a new fight)
            bossLabel = active;
            killed = false;
            engagedAt = 0;
            engagedTemplate = 0;
            PLAYERS.clear();
        }
        lastActive = now;
        if (engaged && engagedTemplate != template) {
            // Re-read the pull snapshot, including any last-second pre-fight corrections.
            PLAYERS.clear();
            engagedAt = now;
            engagedTemplate = template;
            dt = 0;
        }
        Integer grace = HASTE_GRACE.get(boss);
        Set<String> hasteClasses = HASTE_CLASSES.get(boss);
        for (String[] g : scanPlayers) {  // XG|class|haste|slot ids|in your area|name
            if (!engaged && !"1".equals(g[4])) continue;  // at the spawn: only players standing in it
            String name = g[5];
            String key = ShaderFxCommunity.key(name);
            if (key.isEmpty()) continue;
            Player p = PLAYERS.get(key);
            String[] ids = g[3].split(",");
            if (ids.length < SLOTS) continue;
            if (p == null) {
                p = new Player();
                p.first = now;
                p.name = name;
                for (int i = 0; i < SLOTS; i++) p.slot[i] = Integer.MIN_VALUE;
                PLAYERS.put(key, p);
            }
            boolean gap = p.last > 0 && now - p.last > 5000;  // out of sight for a while: start watching again
            if (gap) {
                if (!engaged) p.first = now;
                p.hasteGap = 0;
            }
            p.last = now;
            p.cls = g[1].toLowerCase(Locale.ROOT);
            for (int i = 0; i < SLOTS; i++) {
                int id = i < ids.length ? parseId(ids[i]) : -1;
                if (id != p.slot[i]) {
                    p.slot[i] = id;
                    p.since[i] = now;
                }
            }
            if (engaged) {
                if (p.combatGear == null) {
                    p.combatFirst = now;
                    p.combatGear = p.slot.clone();
                }
                if (!p.weaponsLocked && now - p.combatFirst >= WEAPON_GRACE) {
                    p.combatGear[0] = p.slot[0];
                    p.combatGear[5] = p.slot[5];
                    p.weaponsLocked = true;
                }
            } else {
                int[] cleared = clearedGear.get(key);
                if (cleared != null) {
                    for (int i = 0; i < SLOTS; ++i)
                        if (i != 0 && i != 5 && cleared[i] != p.slot[i]) {
                            clearedGear.remove(key);
                            break;
                        }
                }
                p.forgiven = clearedGear.containsKey(key);
            }
            p.hasteRule = grace != null && hasteClasses != null && hasteClasses.contains(p.cls);
            if (p.hasteRule && engaged) {  // haste is a fight thing: not while waiting at the spawn
                p.hasteGrace = grace;
                if ("1".equals(g[2])) p.hasteGap = 0;
                else if (!gap && p.combatFirst != now) {
                    p.hasteGap += dt;
                    if (p.hasteGap > grace * 1000L) p.hasteBroken = true;
                }
            }
        }
        judgeAll();
    }

    private static int parseId(String s) {
        try {
            return Integer.parseInt(s.trim());
        } catch (RuntimeException e) {
            return -1;
        }
    }

    private static void judgeAll() {
        for (Player p : PLAYERS.values()) judge(p);
    }

    private static void judge(Player p) {
        p.reasons.clear();
        if (p.forgiven) return;
        if (p.hasteBroken)
            p.reasons.add("No haste elixir for over " + (p.hasteGrace >= 120 ? p.hasteGrace / 60 + " minutes" : p.hasteGrace + " s"));
        int[] gear = p.combatGear == null ? p.slot : p.combatGear;
        for (Rule r : RULES) {
            if (!r.bosses.contains(boss)) continue;
            if (r.classes != null && !r.classes.contains(p.cls)) continue;
            if (r.notClasses != null && r.notClasses.contains(p.cls)) continue;
            for (int i = 0; i < SLOTS; i++) {
                if (!r.slots[i]) continue;
                if ((i == 0 || i == 5) && !p.weaponsLocked) continue;
                if (r.empty && i == 5) continue;  // a two-handed weapon leaves the offhand empty: never counts
                String why = test(r, gear[i]);
                if (why != null && !p.reasons.contains(why)) p.reasons.add(why);
            }
        }
    }

    // Inclusive template ranges from v6.17 item_list (slot and subtype), cross-checked
    // against Grimoire item descriptions. Many fishing items have no "fishing" in their name.
    private static final int[] FISHING = {
            58396, 58396, 59288, 59311, 59550, 59550, 59726, 59745, 65106, 65109,
    };
    private static final int[] NOVELTY = {
            17537, 17542, 17650, 17654, 17660, 17661, 20550, 20550, 20715, 20725, 20883, 20914,
            21968, 21968, 21995, 22010, 22093, 22100, 22107, 22117, 22599, 22603, 22605, 22606,
            22616, 22616, 22621, 22623, 30689, 30689, 35120, 35128, 35401, 35401, 35423, 35432,
            35641, 35646, 35658, 35659, 36201, 36205, 36576, 36589, 36642, 36642, 50137, 50143,
            50145, 50152, 50157, 50171, 50177, 50181, 50184, 50198, 50384, 50384, 50574, 50574,
            50586, 50595, 50602, 50602, 50653, 50656, 50797, 50820, 50822, 50836, 50867, 50867,
            51028, 51030, 51147, 51166, 51367, 51372, 51548, 51550, 51554, 51569, 51582, 51582,
            52125, 52148, 52243, 52258, 53100, 53119, 53243, 53244, 53275, 53280, 53360, 53369,
            53375, 53395, 53399, 53403, 53620, 53629, 53631, 53631, 53665, 53668, 54274, 54309,
            54495, 54519, 54927, 54927, 55073, 55087, 55279, 55299, 55409, 55422, 55436, 55448,
            55597, 55620, 55730, 55735, 55756, 55758, 55760, 55762, 55771, 55773, 55970, 55989,
            56103, 56126, 56142, 56150, 56153, 56156, 57223, 57233, 57284, 57291, 57370, 57375,
            57377, 57377, 57385, 57386, 58016, 58021, 58065, 58066, 58539, 58548, 58590, 58600,
            58602, 58606, 58635, 58642, 59272, 59279, 61319, 61321, 61325, 61326, 61387, 61388,
            61403, 61405, 61456, 61456, 61557, 61561, 61566, 61580, 61606, 61606, 61649, 61674,
            61915, 61919, 61942, 61947, 62052, 62071, 62147, 62151, 62252, 62271, 62422, 62428,
            62529, 62563, 62723, 62742, 62755, 62760, 62901, 62914, 63015, 63030, 63141, 63156,
            64063, 64063, 67435, 67442, 68029, 68042, 68112, 68118, 68121, 68185, 69647, 69664,
            70146, 70151, 70153, 70154, 70156, 70157, 73654, 73695, 73717, 73722, 74075, 74079,
            74623, 74627, 76031, 76038, 76261, 76264, 78738, 78773, 78810, 78845, 78975, 78975,
            78977, 78978, 79170, 79183, 79457, 79460, 80122, 80157,
    };
    private static boolean listed(int id, int[] ranges) {
        for (int i = 0; i < ranges.length && ranges[i] <= id; i += 2)
            if (id <= ranges[i + 1]) return true;
        return false;
    }

    /** The reason, if the item in this slot breaks the rule; null if it doesn't, or can't be told. */
    private static String test(Rule r, int id) {
        if (r.empty) return id <= 0 ? r.reason : null;
        if (id <= 0) return null;
        if ((r.fishing && listed(id, FISHING)) || (r.novelty && listed(id, NOVELTY))) return r.reason;
        Item it = ITEMS.get(id);
        if (it == null || it.name.isEmpty()) return null;  // not read yet: never counts
        if (r.fishing && !it.lower.contains("fishing")) return null;
        if (r.novelty && !it.lower.contains("novelty")) return null;
        if (r.nameAny != null) {
            boolean any = false;
            for (String n : r.nameAny) any |= it.lower.contains(n);
            if (!any) return null;
        }
        if (r.nameNone != null)
            for (String n : r.nameNone) if (it.lower.contains(n)) return null;
        if (r.below >= 0 && (it.tier < 0 || it.tier >= r.below)) return null;
        if (r.under >= 0 && it.tier >= r.under) return null;
        if (r.levelBelow >= 0 && (it.level <= 0 || it.level >= r.levelBelow)) return null;
        if (r.rankBelow >= 0) {
            int rank = rankOf(it);
            if (rank <= 0 || rank >= r.rankBelow) return null;  // as good or better, or a cosmetic piece
        }
        return r.reason + ": " + it.name;
    }

    /** The item's rank on the armour ladder: the highest rank whose name part it has; 1 if none; 0 = cosmetic. */
    private static int rankOf(Item it) {
        if (it.lower.contains("cosmetic")) return 0;
        int best = 1;
        for (String[] r : RANKS)
            if (it.lower.contains(r[1])) best = Math.max(best, Integer.parseInt(r[0]));
        return best;
    }

    // ---- what the overlay asks ------------------------------------------------------------------

    private static boolean live(long now) {
        if (boss == null) return false;
        return killed ? now - killedAt < KEEP : now - lastActive < KEEP;
    }

    /** "No Roll" reasons for this player in the fight being judged, or null. */
    static synchronized List<String> reasons(String name, long now) {
        String key = ShaderFxCommunity.key(name);
        if (!live(now)) return null;
        Player p = PLAYERS.get(key);
        return p != null && !p.reasons.isEmpty() ? p.reasons : null;
    }

    /** "key\tNO ROLL\n" for each player who is No Roll now (chat marks their rolls). */
    static synchronized String chatFlags(long now) {
        if (!live(now)) return "";
        StringBuilder b = new StringBuilder();
        for (Map.Entry<String, Player> e : PLAYERS.entrySet())
            if (!e.getValue().reasons.isEmpty()) b.append(e.getKey()).append("\tNO ROLL\n");
        return b.toString();
    }

    static synchronized String spawnStatus() {
        StringBuilder list = new StringBuilder();
        for (Area a : AREAS) if (a.learned) {
            if (list.length() > 0) list.append(", ");
            list.append(a.boss);
        }
        StringBuilder waiting = new StringBuilder();
        for (Area a : AREAS) if (a.auto && !a.learned && RULED.contains(a.boss)) {
            if (waiting.length() > 0) waiting.append(", ");
            waiting.append(a.boss);
        }
        return "Learned spawns: " + (list.length() == 0 ? "none yet" : list)
                + (waiting.length() == 0 ? "" : ". Waiting for idle boss: " + waiting);
    }

    /** For the Community page. */
    static synchronized String summary(long now) {
        if (!live(now)) return "No boss with roll rules fought near you in the last 10 minutes.";
        StringBuilder b = new StringBuilder();
        long ago = (now - (killed ? killedAt : lastActive)) / 60_000;
        b.append(bossLabel).append(killed ? " - killed " + (ago < 1 ? "just now" : ago + " min ago")
                        : engagedAt > 0 ? " - fighting" : " - at the spawn")
                .append(", ").append(PLAYERS.size()).append(" players watched\n");
        int n = 0;
        for (Player p : PLAYERS.values()) {
            if (p.reasons.isEmpty()) continue;
            n++;
            b.append('\n').append(p.name).append(": No Roll\n");
            for (String r : p.reasons) b.append("  - ").append(r).append('\n');
        }
        if (n == 0) b.append("\nNobody is No Roll.");
        return b.toString().trim();
    }

    /** roll_check.txt: everyone's gear at the kill, with levels and verdicts, to check the rules. */
    private static void writeReport(long now) {
        StringBuilder b = new StringBuilder("# No Roll check at the kill of ").append(bossLabel).append(" (")
                .append(new java.util.Date()).append(")\n# slot: item (level, tier) - * = worn the whole time watched\n");
        for (Player p : PLAYERS.values()) {
            b.append('\n').append(p.name).append(" (").append(p.cls).append(", watched ")
                    .append((killedAt - p.first) / 1000).append(" s")
                    .append(p.hasteRule ? ", haste " + (p.hasteBroken ? "BROKEN" : "ok") : "").append(")\n");
            for (int i = 0; i < SLOTS; i++) {
                Item it = ITEMS.get(p.slot[i]);
                b.append("  ").append(SLOT_NAMES[i]).append(": ")
                        .append(p.slot[i] <= 0 ? "(empty)" : it == null ? "#" + p.slot[i] : it.name + " (" + it.level + ", " + it.tier + ")")
                        .append(p.since[i] <= p.first + 2500 ? " *" : "").append('\n');
            }
            for (String r : p.reasons) b.append("  NO ROLL: ").append(r).append('\n');
        }
        final String text = b.toString();
        new Thread(() -> {
            try (java.io.FileOutputStream out = new java.io.FileOutputStream(REPORT)) {
                out.write(text.getBytes(java.nio.charset.StandardCharsets.UTF_8));
            } catch (java.io.IOException | SecurityException ignored) {
                // nowhere to write: the page still shows the verdicts
            }
        }, "ShaderFxRollReport").start();
    }
}
