#include "src/audio/track_title.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "src/audio/tracks.h"

namespace ms {
namespace {

// Every track under bgm/, sorted by stem for binary search. A few stems are the
// client's own misspellings (`AcientForest`, `DragonLoad`, `FightingPinkBeen`),
// and the title is the intended name.
struct Title {
  std::string_view track;
  std::string_view title;
};

constexpr Title kTitles[] = {
    {"AboveTheTreetops", "Above the Treetops"},
    {"AbyssCave", "Abyss Cave"},
    {"AcientForest", "Ancient Forest"},
    {"AcientRemain", "Ancient Remain"},
    {"AltarOfAkayrum", "Altar of Akayrum"},
    {"An occupied coast", "An Occupied Coast"},
    {"AncientMove", "Ancient Move"},
    {"AwakeningOfOldGod", "Awakening of the Old God"},
    {"BattleOnTheDeck", "Battle on the Deck"},
    // Bellona's titles are namu.wiki's.
    {"Bellona-Phase1", "Fractured Sanctum"},
    {"Bellona-Phase1-Insane", "Insane & Hazard"},
    {"Bellona-Phase2", "Hymn of Bellona (Arrange)"},
    {"Bellona-Phase2-Insane", "Insane & Rapture"},
    {"BigMachine", "Big Machine"},
    {"BlackDungeon", "Black Dungeon"},
    {"BloodCage", "Blood Cage"},
    {"BlueWorld", "Blue World"},
    {"BrokenDream", "Broken Dream"},
    {"CaveOfHontale", "Cave of Hontale"},
    {"ChewChew MainTheme", "Chew Chew Main Theme"},
    {"ClockTowerofNightmare", "Clock Tower of Nightmare"},
    {"ConteminatedSea", "Contaminated Sea"},
    {"Courage Unbreakable", "Courage Unbreakable"},
    {"CygnusGarden", "Cygnus Garden"},
    {"Demian Spine", "Demian Spine"},
    {"Demian True", "Demian True"},
    {"DepthOfPain", "Depth of Pain"},
    {"DestroyedFourSeasons", "Destroyed Four Seasons"},
    {"Dispute", "Dispute"},
    {"DragonLoad", "Dragon Road"},
    {"DragonNest", "Dragon Nest"},
    {"ElinForest", "Elin Forest"},
    {"EvilEyes", "Evil Eyes"},
    {"FadedWinter", "Faded Winter"},
    {"FairyTalediffvers", "Fairy Tale"},
    {"FerociousBattlefield", "Ferocious Battlefield"},
    {"Fierce fortress", "Fierce Fortress"},
    {"FightingPinkBeen", "Fighting Pink Bean"},
    {"FloralLife", "Floral Life"},
    {"Forgetfulness", "Forgetfulness"},
    {"FuryOfTheWatcher", "Fury of the Watcher"},
    {"GuardianSlime-Battle", "Guardian Slime Battle"},
    {"HeartofSuffering", "Heart of Suffering"},
    {"Hieijan_nohime", "Hieijan no Hime"},
    {"HighlandStar", "Highland Star"},
    {"HonTale", "Hon Tale"},
    {"HotDesert", "Hot Desert"},
    {"JoyfulTeaParty", "Joyful Tea Party"},
    {"JungleBook", "Jungle Book"},
    {"JunkYard", "Junk Yard"},
    {"LachelntheIllusionCity", "Lacheln, the Illusion City"},
    {"Lake Of Oblivion", "Lake of Oblivion"},
    {"LostSpace", "Lost Space"},
    {"LowGradeOre", "Low Grade Ore"},
    {"Minar'sDream", "Minar's Dream"},
    {"MirrorCage", "Mirror Cage"},
    {"MoonlightShadow", "Moonlight Shadow"},
    {"MushbudForest", "Mushbud Forest"},
    {"OccupiedFortress", "Occupied Fortress"},
    {"PantheonField", "Pantheon Field"},
    {"QueenPalace", "Queen Palace"},
    {"Reborn gods", "Reborn Gods"},
    {"RedWitch", "Red Witch"},
    {"Remembrance", "Remembrance"},
    {"Repentance", "Repentance"},
    {"RestNPeace", "Rest 'n' Peace"},
    {"RuinationOfFourSeasons", "Ruination of Four Seasons"},
    {"Secrets Hidden Under the Sand", "Secrets Hidden Under the Sand"},
    {"Shinin'Harbor", "Shinin' Harbor"},
    {"SolarDeity-DawnOfHope", "Solar Deity: Dawn of Hope"},
    {"SolarDeity-MidnightOfSilence", "Solar Deity: Midnight of Silence"},
    {"SolarDeity-NoonOfJustice", "Solar Deity: Noon of Justice"},
    {"SolarDeity-TwilightOfFlame", "Solar Deity: Twilight of Flame"},
    {"Start the Adventure", "Start the Adventure"},
    {"SubterminalPoint", "Subterminal Point"},
    {"Subway", "Subway"},
    {"SunsetDesert", "Sunset Desert"},
    {"Suu1phase", "Suu Phase 1"},
    {"Suu2phase", "Suu Phase 2"},
    {"Suu3phase", "Suu Phase 3"},
    {"TempleInTheMirror", "Temple in the Mirror"},
    {"TempleOfDarkness", "Temple of Darkness"},
    {"The Ghosts of the Sleepless Gods", "The Ghosts of the Sleepless Gods"},
    {"The Lost City among the Clouds", "The Lost City Among the Clouds"},
    {"The other side of ShangriLa", "The Other Side of Shangri-La"},
    {"TheHolyLand", "The Holy Land"},
    {"TheRaiders", "The Raiders"},
    {"TheTuneOfAzureLight", "The Tune of Azure Light"},
    {"TheWorldsEnd", "The World's End"},
    {"ThroneOfDarkness", "Throne of Darkness"},
    {"TimeChaos", "Time Chaos"},
    {"Voice of Verdict", "Voice of Verdict"},
    {"Volcanic Zone Of Extinction", "Volcanic Zone of Extinction"},
    {"WarmRegard", "Warm Regard"},
    {"WaveofEmptiness", "Wave of Emptiness"},
    {"Wayout of the wilderness", "Way Out of the Wilderness"},
    {"WelcomeToTheHell", "Welcome to the Hell"},
    {"WhereverYouAre", "Wherever You Are"},
    {"WierldForestIntheGirlsdream", "Phantasmal Woods"},
    {"Wisdom Beyond Aspirations", "Wisdom Beyond Aspirations"},
    {"WolfWood", "Wolf Wood"},
    {"WorldHorizon", "World Horizon"},
    {"destructionPerion", "Destruction Perion"},
    {"destructionTown", "Destruction Town"},
    {"knightsStronghold", "Knights Stronghold"},
    {"thefinalWar", "The Final War"},
};

}  // namespace

std::string TrackTitle(std::string_view track) {
  const Title* it = std::lower_bound(
      std::begin(kTitles), std::end(kTitles), track,
      [](const Title& t, std::string_view name) { return t.track < name; });
  if (it == std::end(kTitles) || it->track != track) {
    return std::string(track);
  }
  return std::string(it->title);
}

std::vector<std::string_view> TracksByTitle() {
  std::vector<std::string_view> tracks = BgmTrackNames();
  std::sort(tracks.begin(), tracks.end(),
            [](std::string_view a, std::string_view b) {
              return TrackTitle(a) < TrackTitle(b);
            });
  return tracks;
}

}  // namespace ms
