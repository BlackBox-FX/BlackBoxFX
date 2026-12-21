package top.niunaijun.blackbox.closecode;

import java.io.File;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Locale;
import java.util.Map;
import java.util.Set;

/**
 * Community page, Epona: the server's community ban list. Anyone on it gets "Banned" over their party
 * or raid frame (ShaderFxAddons).
 *
 * The list is Download/ShaderFx/epona_bans.txt, written with the defaults below the first time.
 *   name / alt / alt : reason              a ban
 *   name : reason ; until 2027-03-16       a temp ban, gone after that day
 *   clan: Clan Name                        a blacklisted clan (kept for later: the frames don't know clans yet)
 * Names are compared without caps or spaces. # starts a comment.
 */
final class ShaderFxCommunity {
    private static final File BANS = new File(ShaderFxFiles.DIR, "epona_bans.txt");
    private static final Map<String, String> BANNED = new HashMap<>();  // name key -> reason
    private static final Set<String> CLANS = new HashSet<>();
    private static long fileStamp = -1, nextLook;
    private static String loadedDay = "";
    private static String chatList = "";  // "name key\tBANNED" lines, for the chat roll marks

    private ShaderFxCommunity() {
    }

    // From "Epona Ban list.pdf" (December 2026). Bans it shows as lifted are left out.
    static final String DEFAULTS = ""
            + "# Epona community ban list, for BlackBox FX (Community page). From \"Epona Ban list.pdf\" (Dec 2026).\n"
            + "# One entry a line:   name / alt / alt : reason\n"
            + "# A temp ban ends by itself:   name : reason ; until 2027-03-16\n"
            + "# A blacklisted clan:   clan: Clan Name\n"
            + "# Names are matched without caps or spaces. Lines starting with # are skipped.\n"
            + "# Bans the document shows as lifted aren't here.\n"
            + "\n"
            + "# ---- scamming / drop stealing / botting\n"
            + "AA7 : drop steal, buying an account with $\n"
            + "ALiaKarrar : drop stealing, trying to buy an account\n"
            + "Alrightty / emyr : account share, scam\n"
            + "ArrowandQuiver : dom attempt, drop stealing\n"
            + "Arcane Circle / Arcane ranger : scam\n"
            + "Blessed : botting ; until 2024-10-08\n"
            + "Badruin / needhelp : scam, dual roll\n"
            + "Bang Bang : dice scam\n"
            + "Bloody991 : drop stealing, dom attempt\n"
            + "BBCorry : dice scam\n"
            + "Beton1 : dice scam\n"
            + "CATTHYNGUYEN : drop stealing\n"
            + "Commander Black / Mester Lonergan : scam\n"
            + "Corruptreaper : dice scam\n"
            + "Coppinger / COVID : racism, scamming after ban\n"
            + "Cristy / Yeolsalesman : scam\n"
            + "Crying : drop stealing\n"
            + "DeadlyPoison : transfer scam\n"
            + "Dejla : dom, drop steal\n"
            + "Demon kojin / Kojin Kira : gear / clan bank scam\n"
            + "Demilo / Unity / NaturesValley / NaturesBow : account share, scam\n"
            + "Dolemite : drop steal\n"
            + "Doynok : drop steal\n"
            + "DPS rogue : dice scam\n"
            + "Dragola : scam\n"
            + "Emiya Shirou : dice scam\n"
            + "E Z : scam\n"
            + "F7 : scam\n"
            + "FertileMyrtle / Krixy : dice scam, selling for irl $\n"
            + "Fischer17 : scam\n"
            + "Flamelash : scam attempt\n"
            + "God Hand : drop steal, helping dom\n"
            + "GoGu Ua : drop stealing\n"
            + "Graceful Tears : dice scam\n"
            + "Gele Jr : dice scam\n"
            + "Hunter Queen : drop stealing ; until 2024-03-20\n"
            + "I I / The Power : bought accounts, scam\n"
            + "iceiceice : ks, drop stealing\n"
            + "IBLOOOOWTREES : dice scam\n"
            + "Icing : dice scam\n"
            + "iRogue : scam\n"
            + "JaackT : botting ; until 2024-05-21\n"
            + "JentheFirst : scam\n"
            + "Judges / Sodom / Proverbs / 1Timothy : drop steal, dom attempt\n"
            + "Kahin : scam\n"
            + "Kech : drop stealing, unqualified rolls / calls\n"
            + "Kelthuzad / Oldmate 2 / trophy : drop stealing, dom attempt, scam\n"
            + "Kenze / Soloed : scam, irl $, racism, selling account\n"
            + "KingDayan / Capitol Bra / Black / KingofQueens Goku / Shinigvmi / aradaM / Shabab / iblis / Valorant / Zamurai : continuous scamming\n"
            + "KingRa / King Ra / el Dios : scam, selling gold for irl $\n"
            + "Kitty Love : dice scam\n"
            + "KodakBlack : scam\n"
            + "Kyonaa / qin huan / Huan / Orgue / locker1 : drop stealing, dual logging\n"
            + "Last Stand : dice scam\n"
            + "Leowind / Aemon Targaryan / Senju Tobirama / Wade0 / dracule / Kideomanas : grouping dom clan at boss, racism, scam attempt\n"
            + "Lockman : drop steal\n"
            + "Lost Santos : botting, selling account\n"
            + "MagicDemon / DemonOfKiller : drop stealing\n"
            + "Maple Syrup : scam\n"
            + "Manden : scam\n"
            + "Manfredmegee : scam\n"
            + "Martiin / Motorola : botting\n"
            + "MrBumble : scam\n"
            + "Mr Paradox / Dr Drulittle : broke TOS exploiting support\n"
            + "More Power : drop stealing\n"
            + "Moskov : ks, drop stealing\n"
            + "Monster69 / Br0n3ny : scam, dice scam\n"
            + "Myku / Meimay : scam\n"
            + "NamoET / Valendria : falsely rolling, drop stealing\n"
            + "NobleOne : transfer scam, blackmail\n"
            + "Nobel / Deathpoison : scam\n"
            + "Octoh : scam\n"
            + "Oke / Singularity : scam, selling / giving away account\n"
            + "ooSlapshockoo : scam\n"
            + "Overoll / Overheals / Overrares / OverRoll Bank / OverRoll merch : scam\n"
            + "Penrith : scam\n"
            + "Pukka / xPukka : dice scam\n"
            + "Raven voldrix / Alyyki : dom attempt, drop stealing\n"
            + "Rae Malley / Alaelyan Keene : dice scam\n"
            + "Redbones : scam, drop steal\n"
            + "Rendtail : banned until proven he didn't scam\n"
            + "RichChigga : dice scam, debt\n"
            + "Rosimus : scam\n"
            + "Seed Devourer : scam\n"
            + "SeekingAdvise : scam\n"
            + "Shisk / Aina : scam, dom attempt\n"
            + "SneakyPickles : scam\n"
            + "Sliberius : drop stealing\n"
            + "solared / Zok : account sharing, scam\n"
            + "Spectral : scam\n"
            + "Szo / Sadia : dom attempt\n"
            + "T20 / Concept Vauge : scam\n"
            + "Tankerbell : scam\n"
            + "TEMPRATO : drop stealing\n"
            + "thewarrior55 : drop stealing\n"
            + "Thibs34 : scam\n"
            + "Towelie : scam\n"
            + "Tryhardninja : scam\n"
            + "Unloved : drop stealing\n"
            + "Withinsanity : scam\n"
            + "Yelsina Pheura : scam, drop stealing\n"
            + "Yron Bugh : scam\n"
            + "YTSpectromist : scam\n"
            + "Toussaint : drop stealing\n"
            + "Snoopi : selling toons, dom attempt, drop steal\n"
            + "BloodGrub : drop swapping, dom leader\n"
            + "AstralShift / Dreamerx : drop swapping, dom leader\n"
            + "Natalya : drop swapping\n"
            + "Restore : drop swapping\n"
            + "Supimadek : drop swapping\n"
            + "Im Banned / ImBanned : drop swapping, irl trading, account sharing\n"
            + "Jasmoon : account sharing\n"
            + "Zexh : double rolling, account share, drop stealing\n"
            + "Feitan : double rolling, account share\n"
            + "Sliced : drop steal\n"
            + "Alexander2 / Ohmm : drop steal\n"
            + "Zinko / Sinko : sold account\n"
            + "Mage5 / Z4BUZ4 / S4SUK3 / Z4ABUZA : sexual harassment, irl trading\n"
            + "Ueli : dom attempt\n"
            + "Norwayrogue : dom attempt\n"
            + "Crazy Duck : dom leader\n"
            + "Leloushe : dom attempt\n"
            + "Xur : dom attempt\n"
            + "Bjorn1 : dom attempt\n"
            + "SilentWraith : dom attempt\n"
            + "Snorring / Perception / XxSlenderManxX / wallah / Ammari : dom attempt\n"
            + "Womp / LldokillsLl : botting, gold selling\n"
            + "BoKatana : dom\n"
            + "Ablitiles / Kay Flock / burningarrow / Fires magic : scam, joined dom\n"
            + "WhiteInte : botting ; until 2024-10-27\n"
            + "EliteStar : drop stealing\n"
            + "AFK1 : botting ; until 2024-11-26\n"
            + "GlazarottyBR : drop steal\n"
            + "Astroworld : botting ; until 2025-02-11\n"
            + "DiVictoria : botting ; until 2025-03-05\n"
            + "DeezKillz : botting ; until 2025-03-05\n"
            + "cxoveli : botting\n"
            + "RoadBlock : botting\n"
            + "Fiona Moris : botting ; until 2025-04-04\n"
            + "Kagura Yuri / Natsumi Yuri / Suzanne Yuri : botting ; until 2025-04-20\n"
            + "KINGXWARRIOR : drop stealing\n"
            + "Gon29 : drop stealing\n"
            + "Dooki : didn't return a BT helm from an invalid boss win\n"
            + "Jasp / Merchant A : scam, account sharing\n"
            + "Golden Saint : botting\n"
            + "Lyssa Conway / Lilyan price : drop steal (godly arc band)\n"
            + "Gotteem / Garyboy / Garygirl / DruidBeginings : scam\n"
            + "Pyrex : botting ; until 2026-02-26\n"
            + "Steppz / Finem : buying / selling irl\n"
            + "Shingshing / Loyalty / get stabbed : sold toon, stole clan bank\n"
            + "Spectal : drop steal, scam\n"
            + "Chonnika : botting ; until 2026-02-28\n"
            + "MadSwordsMan : botting ; until 2026-03-08\n"
            + "Culio : drop stealing (TH ring), sold toon\n"
            + "Deadly Arrow : transfer scam\n"
            + "Xavos / Ramos / Xaro / The Demon / Useful / Reos : scam\n"
            + "Peppa : phishing scam\n"
            + "Rezon / Taveo : dice scam\n"
            + "Jayzooted / slyxed / KodakBl4ck / JayJayx : scam, irl trades\n"
            + "Tench : botting ; until 2027-03-16\n"
            + "\n"
            + "# ---- irl $ (buying / selling gold, accounts, sharing toons)\n"
            + "AlbusDumbledore : irl trading\n"
            + "Allstar2 : account selling\n"
            + "Alphabet : shared toon\n"
            + "Allymia : identity theft\n"
            + "ALU CARD : account share\n"
            + "Ambitionz : account sharing\n"
            + "aSimp / Corrina : account sharing\n"
            + "Azuka / janiss3 : account share\n"
            + "B ow : irl purchases\n"
            + "Baby Cool / Soul Mage / Red Mage / Deadly dagger / R Rogue : account sharing\n"
            + "Backpack : account share\n"
            + "Be0wulf / Panther : selling items for irl $\n"
            + "Beda / Opgaurdian : account share / hack\n"
            + "BlurredRogue / Blurry12 / Blurred / AmayaISPRO / GetSmacked / Blurryxx / Murz / SippinLean : bought gold with irl $\n"
            + "Bronsilion / ExoticAlpha : bought account, irl trade, scams\n"
            + "Bumba / Taron Malicos : account was scammed\n"
            + "Center / CRT X : bought account\n"
            + "Chevrolet / DaDPS : account sharing\n"
            + "Cryptosis : irl account trade\n"
            + "DarkChoas / DutchArchery : account share\n"
            + "DEBEN : bought gold for irl\n"
            + "Depressed : scammed account\n"
            + "Diabolos : selling / buying items for irl $\n"
            + "Eser Cihan : account sharing\n"
            + "Eshay : sold account\n"
            + "Fallen One : account selling\n"
            + "Flippers : account selling, joined dom\n"
            + "FPJ / Gabee / Gabeee / TheJuan / Weimarener : self banishment\n"
            + "Flowkey / Madaraa : sold accounts\n"
            + "Gaara Uchiha : account selling\n"
            + "Geebers : trading accounts\n"
            + "Ground : account was scammed\n"
            + "GinoONgLob0o / cotton candy : account sharing\n"
            + "GreyWorm : selling gear for irl $\n"
            + "Ghita : bought & sold account to dom ; until 2024-04-21\n"
            + "Gilnartsu / slayer7 : account sharing, double rolling\n"
            + "Gofannon : bought account\n"
            + "Gucci Socks / angel iris : buying gold with $\n"
            + "Gurcyn Quinliva : irl, joined dom\n"
            + "Hayat / Dunya / sheytana / The Huldra / Lev Sheli : bought account, dom chief\n"
            + "Healerofberry / Lillya / Manaphy Shiny / XfairyBonesX / Greenarroweye / SpiderWomen / Spider-Man : bought toons\n"
            + "Infernoblaze : shares toon\n"
            + "Ivory / Dankist / Mordex : sold account\n"
            + "Jinwooo : irl account trade, scammed\n"
            + "Jonathan Le : buying items for irl $\n"
            + "Katas / Vec : irl trading\n"
            + "Kaos1 : offered irl trade\n"
            + "KauanBR77 : buying accounts\n"
            + "KilluaZoldyck / Hina Amano / magi aladin / MrMiles / Coriolis / Faesbh : scammed account, account sharing\n"
            + "Alibaba Saluja : drop stealing\n"
            + "KoalaCam : sold account\n"
            + "LAZARUS81 : sold account\n"
            + "Lazybow : account sharing, double rolling\n"
            + "LeEpicMeme : account selling\n"
            + "Lire Eryuell : account selling / buying\n"
            + "Lord Maximus : selling gold for irl $\n"
            + "Llylard : selling account\n"
            + "Loomickey73 : account sharing, dom\n"
            + "Lukasdiborre / Luksdiborrre : account sharing\n"
            + "Lunarf : buying gold\n"
            + "MakinItRain / Garanak : account sharing, irl trade\n"
            + "Mandalorian / Zen Oh / Master Roshi / Master Oogway / Kyloren / King Kai : bought / scammed account\n"
            + "Manfred / smileb4death : account share\n"
            + "Mash Potato / Seriphem / Elinora : shared account\n"
            + "MR REDS / Taskill Lees : account sharing\n"
            + "MrWish / MrTiger / MrGin / TigerFishay / MrStar : sold account\n"
            + "m0dexus : buying gold / gear with irl $\n"
            + "MPHIL : buying / selling gold for irl\n"
            + "M7TARF / r0n / UFB : account selling\n"
            + "Nesuko / Thalia / Safety / Voids / sauced / MurderousIntent : account sharing (alts of Sonohead)\n"
            + "NeilanWar : account hacked\n"
            + "Nitu620 / ItzMe / Nites620 : account sharing, double rolling\n"
            + "Nozarash : sold account\n"
            + "Nyssa Al Ghul : sold account, scam\n"
            + "Od1n : account share\n"
            + "One Trick : account sharing\n"
            + "Pentonix : selling items for irl $\n"
            + "Philo Beddoe : account sell\n"
            + "Red phoenix : account sharing\n"
            + "RileyReid : sold account\n"
            + "Rodisol / The Gladiator : account share\n"
            + "RondeRanger / Mijnor : selling for irl $\n"
            + "Rosso / Fury : sold account\n"
            + "Runyan Hurricane / Yujji / Runyan shop : account sharing\n"
            + "Rxsciza / Nebrod : selling gold for irl $\n"
            + "Sacred Blue : bought account\n"
            + "Safize : selling gold for irl $\n"
            + "Schizo : account selling\n"
            + "ShadowLurker : paid cash for item\n"
            + "Sheila Larson : bought gear for irl $\n"
            + "Sighlence / liar / Sonohead / Thaddia / Skeptic : account sharing, sold account\n"
            + "Sir Khan : selling / buying with irl $\n"
            + "SilentKiller14 : account selling\n"
            + "SnowLeoperd : account selling\n"
            + "Soul burn : account sharing\n"
            + "Stynger : selling account\n"
            + "Sudden Death : account hacked\n"
            + "Sukazy / Gatuna / Alpha lag / Bloodborne / Tokimi : account sharing\n"
            + "Swervin Mervin / Optimus Grime : buying / selling for irl $\n"
            + "TankySpanky : account share\n"
            + "TempestPrincess / Indra Otsutsuki : account buy / sell\n"
            + "Tolkien : account scammed / sold\n"
            + "Tony Cheese / Clapped / Carsilla Card : sold account\n"
            + "Trupiara : account sharing\n"
            + "WarriorofOz / SirChocho : account share\n"
            + "Weak3n / itzmynature / icystar / pixelite / perfectium : account sharing\n"
            + "xStalkerx / xWarx : account sharing\n"
            + "Yaids : account selling\n"
            + "Alcazzar : severe racism\n"
            + "Allpashion / Thyking : server domination\n"
            + "archerGM : botting\n"
            + "CMEPTb : speed hacking\n"
            + "culprit : harassment\n"
            + "FriedRice : tampering with a vote\n"
            + "JayTC : racism\n"
            + "Kim K : dom attempt\n"
            + "Lady Morwen : dom attempt\n"
            + "Langit : botting\n"
            + "Lumnai Victus : harassment\n"
            + "Medalofhonor : generating gold, harassment\n"
            + "Phantom Dancer / Ardent crusader : dom attempt\n"
            + "Flawless : dom attempt\n"
            + "Roshi : dom attempt, harassment\n"
            + "small weiner : dom attempt\n"
            + "Stunlock : harassment\n"
            + "ThotSheWasLvl18 : racism, trying to buy accounts\n"
            + "TownRaid : dom attempt\n"
            + "Treeebeard : harassment\n"
            + "Valla X : botting\n"
            + "YoungMac : tried to buy toon\n"
            + "X Jab : account sell, dom attempt\n"
            + "zDaggg : botting ; until 2023-01-01\n"
            + "ZERATU : repeated ks\n"
            + "Zioqy : dom attempt\n"
            + "IGotRange / Devoted : dom attempt\n"
            + "Mansur Rogue / Demon War / Tatarin95 / Alsy / Alsu Dryid : rolling while late ; until 2025-03-30\n"
            + "ItzJay685 : trying to buy gold\n"
            + "Nitropepsi : sold account\n"
            + "Smashurmon : dom attempt\n"
            + "Wiro / Auori : failed to comply with audit\n"
            + "Xmoo : account sale\n"
            + "MolsonExport / MolsonTheGreat / LabathTheDruid / Voldemort : account sharing\n"
            + "Nocebo / Think Twice / BigHeals : sold account\n"
            + "Lugnutz : alt of a dom-banned player\n"
            + "SirSeb / Striders : bought toon\n"
            + "Mustarrd / Raviolii / Redacted : irl transactions\n"
            + "Oiii : sold toon\n"
            + "Basha / Baresto : sold toon, dom\n"
            + "Onyx Breeze : sold toon, dom\n"
            + "medium / Ancient methods / grifith / second method / no drugs : sold account\n"
            + "Kaws : irl gold / account selling\n"
            + "Malum / OG Warlord / Smokie / Phanoja Baughan : account sharing, ban evading\n"
            + "Sandwichman : sold account, dom\n"
            + "Endeavor / Urek / Axen : sold account, dom\n"
            + "xOmnia / Qustionable / Accuracy / noodlesoup : irl account trading\n"
            + "Elfster / Zathura / Zathuro : irl trading\n"
            + "SanadQ8 / SanadQ7 / SanadQ6 : sold account, joined dom\n"
            + "Alwhme / be quiet : sold account, went dom\n"
            + "Bonkydonk / Oisinmaccuhail / Fionnmaccuhail / Healyheals / Lockboy : sold / given account\n"
            + "Verso / Renoir / MadameGazelle : sold account\n"
            + "FireXxX / FireShop : bought gold for irl, scam\n"
            + "VocanT : sold account\n"
            + "Olenkold Fisher / Jibber Jabber / Olenkold : account lost to a scam link\n"
            + "LastGuy : sold account, leeching\n"
            + "GeminiQueen : account sharing\n"
            + "CredibleHulk / GokuTheMonkey / AllJutsuNoTalk : double rolling, account sharing\n"
            + "Soupcan / Resplendent / Little Ruh / Cynthesis / Soapcan / Please : account sharing\n"
            + "Luq / Robbery : gifted / sold / shared account\n"
            + "G wagon / M5 cs / FireEmperor : irl transactions\n"
            + "mkw : irl transactions\n"
            + "Ala flynwea / xWraith : account sharing\n"
            + "Tinyrogue7 / lady yunafreya : account sharing\n"
            + "Bijshooter / Player12345678 / BeardedIceStick / SmellyIndian / MonkeyBusiness : irl selling\n"
            + "\n"
            + "# ---- other\n"
            + "MartinX : dom attempt\n"
            + "Fizzer : harassment, toxicity\n"
            + "Barney Heals : failed gear audit\n"
            + "IceEmpress / Dolce Vita : double rolling\n"
            + "ThePain : double rolling\n"
            + "Number one / Kinggg / Warriorrr / 0devil0 : double rolling, joined dom\n"
            + "Makkauhijau : joined dom\n"
            + "Zeios / DEMON HEART : dom alt\n"
            + "Sukunaseal / Merwin / Beyound : double rolling\n"
            + "Makito : suspicious behavior, alleged irl transactions\n"
            + "Aice / Semsiller : alt of Rezon\n"
            + "HP / Tata Escobar : account shared with dom\n"
            + "Tereza / Tonnia / Angelina Jollie : double rolling, vote manipulation\n"
            + "Shannu / GH0ST OoO / PREDATOR 0 : double rolling, ban evading\n"
            + "Sanguine Shadow / Pitch Black / RichOneDay / Ghostly flame / Sanguine shot / Back Burner / IShootThings / TasteOfFlame : ban evading\n"
            + "RitaWu / RitaWen / Zorr : double rolling, account sharing, scam\n"
            + "The Nightmare0 : double rolling, leeching\n"
            + "Disaster0 : alt detection\n"
            + "Namose / NamoseR / NamoseD : alt of Disaster0\n"
            + "Bohammad2002 : failed gear audit\n"
            + "Guruviking : ban evading\n"
            + "\n"
            + "# ---- joined / helped dom clans\n"
            + "Y03 / MERCENARIO69 / MERCENARIO 69 : helping dom clan\n"
            + "Deianira / LA Power : joined dom\n"
            + "Milcah / Sheida / Renovate : joined dom\n"
            + "Aladinas : joined dom\n"
            + "TrieuVan : dom\n"
            + "Uzumymw : dom\n"
            + "ULP / Unami / ULPRogue / CloutedJay / LoveWarrior / Loveblu / Aimi / IXIXI / DruidMax / Untouch able : helping dom, account sharing, dual rolling\n"
            + "Basicsman : dom\n"
            + "HYLOSSS : joined / assisted dom\n"
            + "Asian Cutie / Miltzheim / Kafka : helping dom clans\n"
            + "Ocantias : joined dom\n"
            + "Goldenfkr / Der Ritter : joined dom\n"
            + "Hossain firoj : dom\n"
            + "Mateu / Unoreverse : botting ; until 2025-03-06\n"
            + "VXV : dom\n"
            + "Ousen : dom\n"
            + "Legendry : dom\n"
            + "Genjiro : dom\n"
            + "Alalu / FixMe / Lumini : dom\n"
            + "Back Door : dom\n"
            + "MasterNinja : dom\n"
            + "Hegemony : dom\n"
            + "CLYD3 : dom\n"
            + "ITzJay : joined dom\n"
            + "Hoar1 : joined dom\n"
            + "xSwervo : helping dom\n"
            + "Qing Feng / Bing Feng / Vaelora : joined dom\n"
            + "CuongThieuGia / CuingThieuGia : joined dom\n"
            + "SHIELDING / 1st strike / Coookies / Hemoglobin / Aggressivee : joined dom\n"
            + "AllMightU : helping dom\n"
            + "Ruter2 : helping dom\n"
            + "MoBrisa : joined dom\n"
            + "Retals : joined dom\n"
            + "Di3SEL : joined / helping dom\n"
            + "Nerius : dom\n"
            + "littlelockN : dom\n"
            + "Player5586 : dom\n"
            + "Falicity : dom\n"
            + "Skill Issue : dom\n"
            + "\n"
            + "# ---- blanket dom attempt bans\n"
            + "2Bright4YOu / 2Sharp4You / AbubakakrDruid / AegonTargaryen / Aimbow / AlabamaHammer / Asmongold / Bee19 / Begi / Ben10Inches : dom attempt\n"
            + "Bereto / BigMacc / Blutrot / BossFighter2k11 / Celery Heals / Chicken Nuggey / Counting Down / Critty / CrownN : dom attempt\n"
            + "Demirep / Demon69 / Dino Nuggey / DuFontu / Dumble / Dumbledoresnan / Dumbwarrior / DylanZeDruid / Dynx / Dyth : dom attempt\n"
            + "EliteScarFac3 / Expensive Touch / ExplodingSushi / FerghusTheExile / FrontDoor / GoingRogue / Golden Turtle / HittinUhLick / IClownI / Iced0utBenz : dom attempt\n"
            + "Infy / Johnuwick / Jon MacKimmi / Jotlee / Katrina9 / Kidemonas / Kleos / KyrieIrving / Lagging / Lisa Owen : dom attempt\n"
            + "LittleBigMac / Damnitbobby / Luis1014 / M8ty / Magnito / Mini Uzi / CorpseGrinder / Histronix / McMilli / Mnhson / MortySmith : dom attempt\n"
            + "Motleyfool / Ms Bruiser / MysticRebellion / Oldmate2 / Ooooop / Patrick Bateman / Brasileiro / Alain / WFO / YungWFOisDead : dom attempt\n"
            + "Perona / Queen Liv / QwertyLocker / QwertyRanger / RabadonDeathcap / Rad0r / Rafal / Razorthorn / Red Dolphin / Renin : dom attempt\n"
            + "Restricted / Retina / Romyr Goff / Ryujin Jakka / Sejuani / Selenium / Shandy / Sharpy123 / Silic0ne / Sjoph : dom attempt\n"
            + "Skraz / SoundOfStorm / Spot On / Squanjen / Toritejo / Strawhat / Sturmgewehr90 / Teaq / The Daedalus / Themagicjo : dom attempt\n"
            + "TwentyOne / UncleIroh / VikingSs / Vosegus / WadeO / XFaradayX / Xiaooo / Xoas / ZeroToHero / Zexhs / Zylath : dom attempt\n"
            + "Fsh / Gojo sat0ru / iGotRange / loboFenrir / morganna97 / qup / saleh123 / xDasH22 / xHot / Zhain / Zhains / BigBeefyWarrior : dom attempt\n"
            + "Swift Sparrow / Swift Sterling / Splishy Splashy / ClanStashHouse / Selfish Seafish / Tfff / Lightning Mage : alts of dom player Skraz, ban evading\n"
            + "\n"
            + "# ---- blacklisted clans\n"
            + "clan: LaughinCoffinGomorrah\n"
            + "clan: Guild\n"
            + "clan: Fallen Sword\n"
            + "clan: We are VR\n"
            + "clan: Deception\n"
            + "clan: Analchy\n"
            + "clan: Gremlins\n"
            + "clan: Hard Feelings\n"
            + "clan: Delinquents\n"
            + "clan: Strawhats\n"
            + "clan: Finished\n"
            + "clan: Flawless\n"
            + "clan: Icons\n"
            + "clan: TheDynasty\n"
            + "clan: Azerus\n"
            + "clan: Shadow Sect\n"
            + "clan: Varvariii\n"
            + "clan: Players\n"
            + "clan: Euphoria\n"
            + "clan: Paranoid\n"
            + "clan: Bonecrusher\n"
            + "clan: PHOENIX\n"
            + "clan: EPONA IS PYRAMID\n"
            + "clan: Unite2Fight\n"
            + "clan: Venomous Fury\n"
            + "clan: Yahweh\n"
            + "clan: Iluminati\n"
            + "clan: pyro\n";

    /** "Chicken Nuggey" and "chickennuggey" are the same name. */
    static String key(String name) {
        if (name == null) return "";
        StringBuilder b = new StringBuilder(name.length());
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            if (!Character.isWhitespace(c)) b.append(Character.toLowerCase(c));
        }
        return b.toString();
    }

    /** Why this player is banned, or null if they aren't. */
    static synchronized String banReason(String name, long now) {
        load(now);
        String k = key(name);
        return k.isEmpty() ? null : BANNED.get(k);
    }

    /** Everyone on the ban list, for the chat: one "name key\tBANNED" a line. */
    static synchronized String chatFlags(long now) {
        load(now);
        return chatList;
    }

    /** Reads the list (again, if the file changed or a new day began). Writes the defaults if there is no file. */
    private static void load(long now) {
        if (now < nextLook) return;
        nextLook = now + 5000;
        if (!BANS.exists()) {
            try {
                BANS.getParentFile().mkdirs();
                try (java.io.FileOutputStream out = new java.io.FileOutputStream(BANS)) {
                    out.write(DEFAULTS.getBytes(java.nio.charset.StandardCharsets.UTF_8));
                }
            } catch (java.io.IOException | SecurityException ignored) {
                // can't write it: use the defaults from memory
            }
        }
        String today = new SimpleDateFormat("yyyy-MM-dd", Locale.ROOT).format(new Date());
        long stamp = BANS.lastModified();
        if (stamp == fileStamp && today.equals(loadedDay) && !BANNED.isEmpty()) return;
        fileStamp = stamp;
        loadedDay = today;
        String text = ShaderFxFiles.read(BANS);
        parse(text != null ? text : DEFAULTS, today);
    }

    static void parse(String text, String today) {
        BANNED.clear();
        CLANS.clear();
        for (String line : text.split("\n")) {
            int hash = line.indexOf('#');
            if (hash >= 0) line = line.substring(0, hash);
            line = line.trim();
            int colon = line.indexOf(':');
            if (colon <= 0) continue;
            String names = line.substring(0, colon).trim(), reason = line.substring(colon + 1).trim();
            if (names.equalsIgnoreCase("clan")) {
                if (!reason.isEmpty()) CLANS.add(key(reason));
                continue;
            }
            int semi = reason.indexOf(';');
            if (semi >= 0) {
                String extra = reason.substring(semi + 1).trim().toLowerCase(Locale.ROOT);
                reason = reason.substring(0, semi).trim();
                if (extra.startsWith("until")) {
                    String day = extra.substring(5).trim();
                    if (day.length() >= 10 && day.substring(0, 10).compareTo(today) < 0) continue;  // over
                    if (day.length() >= 10) reason += " (until " + day.substring(0, 10) + ")";
                }
            }
            if (reason.isEmpty()) reason = "on the ban list";
            for (String n : names.split("/")) {
                String k = key(n);
                if (!k.isEmpty()) BANNED.put(k, reason);
            }
        }
        StringBuilder b = new StringBuilder();
        for (String k : BANNED.keySet()) b.append(k).append("\tBANNED\n");
        chatList = b.toString();
    }
}
