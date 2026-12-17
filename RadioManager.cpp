#include "RadioManager.h"
#include "BassAudio.h"
#include "MiniJson.h"

#include "plugin.h"
#include "CPad.h"
#include "CVehicle.h"
#include "CTimer.h"
#include "CFont.h"
#include "CSprite2d.h"
#include "CRect.h"
#include "CRGBA.h"
#include "CCamera.h"
#include "CMenuManager.h"
#include "RenderWare.h"

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <cstdio>
#include <random>
#include <sstream>
#include <utility>
#include <ctime>
#include <cstdint>
#include <unordered_map>
#include <cctype>

using namespace plugin;

namespace {
BassAudio g_audio;
std::mt19937 g_random(static_cast<unsigned int>(GetTickCount()));

struct VehicleRadioState {
    int modelId = -1;
    int stationIndex = 0;
};

// A vehicle pointer identifies the actual in-memory vehicle instance. This lets
// two cars of the same model remember different stations during one game session.
std::unordered_map<std::uintptr_t, VehicleRadioState> g_vehicleRadioStates;
std::uintptr_t g_currentVehicleKey = 0;

int RandomInt(int minValue, int maxValue) {
    if (maxValue < minValue) std::swap(minValue, maxValue);
    std::uniform_int_distribution<int> distribution(minValue, maxValue);
    return distribution(g_random);
}

bool RandomChance(unsigned int percent) {
    if (percent == 0) return false;
    if (percent >= 100) return true;
    return RandomInt(1, 100) <= static_cast<int>(percent);
}

float ClampVolume(float value) {
    if (value < 0.0f) return 0.0f;
    if (value > 1.0f) return 1.0f;
    return value;
}

std::wstring GetGameDirectory() {
    wchar_t buffer[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    std::wstring path(buffer);
    const std::size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) path.resize(slash);
    return path;
}

std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
    if (count <= 0) return std::wstring(value.begin(), value.end());
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, &result[0], count);
    if (!result.empty() && result.back() == L'\0') result.pop_back();
    return result;
}

std::wstring BuildRadioPath(const std::wstring& gameDir, const std::string& relative) {
    std::wstring result = gameDir;
    if (!result.empty() && result.back() != L'\\') result += L'\\';
    std::wstring rel = Utf8ToWide(relative);
    std::replace(rel.begin(), rel.end(), L'/', L'\\');
    if (rel.rfind(L"data\\radio\\", 0) == 0) result += rel;
    else result += L"data\\radio\\" + rel;
    return result;
}

std::string NarrowPath(const std::wstring& value) {
    if (value.empty()) return {};
    const int count = WideCharToMultiByte(CP_ACP, 0, value.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (count <= 0) return {};
    std::string result(static_cast<std::size_t>(count), '\0');
    WideCharToMultiByte(CP_ACP, 0, value.c_str(), -1, &result[0], count, nullptr, nullptr);
    if (!result.empty() && result.back() == '\0') result.pop_back();
    return result;
}

unsigned int GameTimeMs() {
    return static_cast<unsigned int>(CTimer::m_snTimeInMilliseconds);
}

void DrawOutline(float left, float top, float right, float bottom, const CRGBA& colour, float thickness) {
    CSprite2d::DrawRect(CRect(left, top, right, top + thickness), colour);
    CSprite2d::DrawRect(CRect(left, bottom - thickness, right, bottom), colour);
    CSprite2d::DrawRect(CRect(left, top, left + thickness, bottom), colour);
    CSprite2d::DrawRect(CRect(right - thickness, top, right, bottom), colour);
}

CVehicle* GetPlayerRadioVehicle() {
    CPed* ped = FindPlayerPed();
    if (!ped || !ped->bInVehicle || !ped->m_pVehicle) return nullptr;
    CVehicle* vehicle = ped->m_pVehicle;
    if (vehicle->m_vehicleAudio.m_settings.m_nRadioType != RADIO_CIVILIAN) return nullptr;
    return vehicle;
}

}

std::vector<RadioManager::Station> RadioManager::s_stations;
std::vector<RadioManager::DurationProbeEntry> RadioManager::s_durationProbe;
std::size_t RadioManager::s_durationProbeIndex = 0;
int RadioManager::s_currentStation = 0;
int RadioManager::s_selectedStation = 0;
bool RadioManager::s_initialized = false;
bool RadioManager::s_broadcastsStarted = false;
bool RadioManager::s_wheelOpen = false;
bool RadioManager::s_rwReady = false;
bool RadioManager::s_iconsPending = false;
std::size_t RadioManager::s_iconLoadIndex = 0;
bool RadioManager::s_cameraMouseLocked = false;
bool RadioManager::s_previousMouseCameraEnabled = true;
unsigned int RadioManager::s_previewUntil = 0;
std::wstring RadioManager::s_gameDirectory;
float RadioManager::s_selectorX = 0.0f;
float RadioManager::s_selectorY = 0.0f;
float RadioManager::s_masterVolume = 1.0f;
float RadioManager::s_musicVolume = 0.90f;
float RadioManager::s_djVolume = 0.95f;
float RadioManager::s_advertVolume = 0.90f;
float RadioManager::s_jingleVolume = 0.90f;
bool RadioManager::s_audioOutputActive = false;
bool RadioManager::s_audioOutputPaused = false;
bool RadioManager::s_gameAudioPauseLatched = false;
bool RadioManager::s_menuDrawPauseLatched = false;
bool RadioManager::s_audioStartFailed = false;
int RadioManager::s_audioStationIndex = -1;
unsigned int RadioManager::s_audioSegmentStartedAt = 0;
std::string RadioManager::s_audioFilename;

void RadioManager::WriteLog(const std::string& message) {
    std::ofstream out("CustomRadio.log", std::ios::app);
    if (out) out << "[CustomRadio] " << message << "\n";
}

bool RadioManager::LoadStations() {
    std::wstring configPath = s_gameDirectory;
    if (!configPath.empty() && configPath.back() != L'\\') configPath += L'\\';
    configPath += L"data\\radio\\radio.dat";

    FILE* configFile = nullptr;
    if (_wfopen_s(&configFile, configPath.c_str(), L"rb") != 0 || !configFile) {
        WriteLog("Cannot open data/radio/radio.dat");
        return false;
    }

    std::string jsonText;
    char readBuffer[4096];
    std::size_t bytesRead = 0;
    while ((bytesRead = std::fread(readBuffer, 1, sizeof(readBuffer), configFile)) > 0) {
        jsonText.append(readBuffer, bytesRead);
    }
    std::fclose(configFile);

    if (jsonText.size() >= 3 &&
        static_cast<unsigned char>(jsonText[0]) == 0xEF &&
        static_cast<unsigned char>(jsonText[1]) == 0xBB &&
        static_cast<unsigned char>(jsonText[2]) == 0xBF) {
        jsonText.erase(0, 3);
    }

    crjson::Value root;
    std::string parseError;
    crjson::Parser parser(jsonText);
    if (!parser.Parse(root, parseError)) {
        WriteLog("radio.dat JSON parse error: " + parseError);
        return false;
    }

    const crjson::Value& settings = root["settings"];
    s_masterVolume = ClampVolume(static_cast<float>(settings["masterVolume"].asNumber(1.0)));
    s_musicVolume = ClampVolume(static_cast<float>(settings["musicVolume"].asNumber(0.90)));
    s_djVolume = ClampVolume(static_cast<float>(settings["djVolume"].asNumber(0.95)));
    s_advertVolume = ClampVolume(static_cast<float>(settings["advertVolume"].asNumber(0.90)));
    s_jingleVolume = ClampVolume(static_cast<float>(settings["jingleVolume"].asNumber(0.90)));

    const crjson::Value& radioArray = root["radio"];
    if (radioArray.type != crjson::Value::Type::Array) {
        WriteLog("radio.dat does not contain a 'radio' array");
        return false;
    }

    s_stations.clear();
    for (std::size_t i = 0; i < radioArray.size(); ++i) {
        const crjson::Value& sourceStation = radioArray[i];
        Station station;
        station.shortName = sourceStation["name"].asString();
        station.displayName = sourceStation["displayName"].asString(station.shortName);
        station.iconFile = sourceStation["icon"].asString();
        station.advertEveryMin = static_cast<unsigned int>(std::max(1.0, sourceStation["advertEveryMin"].asNumber(2.0)));
        station.advertEveryMax = static_cast<unsigned int>(std::max(static_cast<double>(station.advertEveryMin), sourceStation["advertEveryMax"].asNumber(4.0)));
        station.advertCountMin = static_cast<unsigned int>(std::max(1.0, sourceStation["advertCountMin"].asNumber(1.0)));
        station.advertCountMax = static_cast<unsigned int>(std::max(static_cast<double>(station.advertCountMin), sourceStation["advertCountMax"].asNumber(2.0)));
        station.djChance = static_cast<unsigned int>(std::max(0.0, std::min(100.0, sourceStation["djChance"].asNumber(35.0))));
        station.jingleChance = static_cast<unsigned int>(std::max(0.0, std::min(100.0, sourceStation["jingleChance"].asNumber(30.0))));
        if (sourceStation["shuffle"].type == crjson::Value::Type::Boolean) {
            station.shuffleTracks = sourceStation["shuffle"].boolean;
        }

        const crjson::Value& tracks = sourceStation["tracks"];
        if (tracks.type == crjson::Value::Type::Array) {
            for (std::size_t j = 0; j < tracks.size(); ++j) {
                const crjson::Value& sourceTrack = tracks[j];
                Track track;
                track.name = sourceTrack["name"].asString("Untitled track");
                track.filename = sourceTrack["filename"].asString();
                track.volume = ClampVolume(static_cast<float>(sourceTrack["volume"].asNumber(1.0)));
                const double length = sourceTrack["length"].asNumber(0.0);
                track.lengthMs = length > 0.0 ? static_cast<unsigned int>(length) : 0;
                if (!track.filename.empty()) station.tracks.push_back(std::move(track));
            }
        }

        const auto parseClipList = [](const crjson::Value& array, std::vector<Clip>& target, const char* prefix) {
            if (array.type != crjson::Value::Type::Array) return;
            for (std::size_t n = 0; n < array.size(); ++n) {
                const crjson::Value& sourceClip = array[n];
                Clip clip;
                if (sourceClip.type == crjson::Value::Type::String) {
                    clip.filename = sourceClip.asString();
                    clip.name = std::string(prefix) + " " + std::to_string(n + 1);
                } else {
                    clip.name = sourceClip["name"].asString(std::string(prefix) + " " + std::to_string(n + 1));
                    clip.filename = sourceClip["filename"].asString();
                    clip.volume = ClampVolume(static_cast<float>(sourceClip["volume"].asNumber(1.0)));
                    const double length = sourceClip["length"].asNumber(0.0);
                    clip.lengthMs = length > 0.0 ? static_cast<unsigned int>(length) : 0;
                }
                if (!clip.filename.empty()) target.push_back(std::move(clip));
            }
        };

        const crjson::Value& dj = sourceStation["dj"];
        parseClipList(dj["intro"], station.djIntro, "DJ intro");
        parseClipList(dj["betweenTracks"], station.djBetween, "DJ");
        parseClipList(dj["outro"], station.djOutro, "DJ outro");
        if (station.djIntro.empty()) parseClipList(sourceStation["djIntro"], station.djIntro, "DJ intro");
        if (station.djBetween.empty()) parseClipList(sourceStation["djBetween"], station.djBetween, "DJ");
        if (station.djOutro.empty()) parseClipList(sourceStation["djOutro"], station.djOutro, "DJ outro");

        if (sourceStation["adverts"].type == crjson::Value::Type::Array) {
            parseClipList(sourceStation["adverts"], station.adverts, "Advert");
        } else {
            parseClipList(sourceStation["commercials"], station.adverts, "Advert");
        }
        parseClipList(sourceStation["jingles"], station.jingles, "Jingle");

        if (station.shortName.empty()) station.shortName = "STATION_" + std::to_string(i);
        if (station.displayName.empty()) station.displayName = station.shortName;
        if (!station.tracks.empty() && station.shuffleTracks) {
            std::shuffle(station.tracks.begin(), station.tracks.end(), g_random);
        }
        station.nextAdvertAt = static_cast<unsigned int>(RandomInt(
            static_cast<int>(station.advertEveryMin), static_cast<int>(station.advertEveryMax)));
        s_stations.push_back(std::move(station));
    }

    if (s_stations.empty()) {
        WriteLog("radio.dat contains no stations");
        return false;
    }

    const std::string firstName = s_stations.front().shortName;
    if (firstName != "OFF" && firstName != "DISABLED" && firstName != "RADIO_OFF") {
        Station off;
        off.shortName = "OFF";
        off.displayName = "RADIO OFF";
        s_stations.insert(s_stations.begin(), std::move(off));
    }

    std::size_t totalTracks = 0;
    std::size_t totalClips = 0;
    for (const Station& station : s_stations) {
        totalTracks += station.tracks.size();
        totalClips += station.djIntro.size() + station.djBetween.size() + station.djOutro.size();
        totalClips += station.adverts.size() + station.jingles.size();
    }
    WriteLog("Loaded " + std::to_string(s_stations.size()) + " stations, " +
             std::to_string(totalTracks) + " tracks and " + std::to_string(totalClips) + " radio inserts");
    return true;
}

void RadioManager::PrepareDurationProbe() {
    s_durationProbe.clear();
    s_durationProbeIndex = 0;

    for (Station& station : s_stations) {
        for (Track& track : station.tracks) {
            if (track.lengthMs == 0) s_durationProbe.push_back({ &track.filename, &track.lengthMs });
        }
        auto addClips = [](std::vector<Clip>& clips, std::vector<DurationProbeEntry>& probe) {
            for (Clip& clip : clips) {
                if (clip.lengthMs == 0) probe.push_back({ &clip.filename, &clip.lengthMs });
            }
        };
        addClips(station.djIntro, s_durationProbe);
        addClips(station.djBetween, s_durationProbe);
        addClips(station.djOutro, s_durationProbe);
        addClips(station.adverts, s_durationProbe);
        addClips(station.jingles, s_durationProbe);
    }
    WriteLog("Prepared duration scan for " + std::to_string(s_durationProbe.size()) + " media files");
}

void RadioManager::ProcessDurationProbe(unsigned int maxFilesPerTick) {
    if (s_broadcastsStarted) return;

    if (!g_audio.IsReady()) {
        for (DurationProbeEntry& entry : s_durationProbe) {
            if (entry.lengthMs && *entry.lengthMs == 0) {
                const std::string& file = *entry.filename;
                const bool likelyTrack = file.find("track") != std::string::npos || file.find("Track") != std::string::npos;
                *entry.lengthMs = likelyTrack ? 180000u : 6000u;
            }
        }
        s_durationProbeIndex = s_durationProbe.size();
    } else {
        unsigned int processed = 0;
        while (s_durationProbeIndex < s_durationProbe.size() && processed < maxFilesPerTick) {
            DurationProbeEntry& entry = s_durationProbe[s_durationProbeIndex++];
            ++processed;
            if (!entry.filename || !entry.lengthMs) continue;
            unsigned int duration = 0;
            const std::wstring path = BuildRadioPath(s_gameDirectory, *entry.filename);
            if (g_audio.GetFileDurationMs(path, duration)) {
                *entry.lengthMs = duration;
            } else {
                *entry.lengthMs = 0;
                WriteLog("Duration scan failed; item will be skipped: " + *entry.filename);
            }
        }
    }

    if (s_durationProbeIndex >= s_durationProbe.size()) {
        InitializeStationBroadcasts(GameTimeMs());
    }
}

void RadioManager::InitializeStationBroadcasts(unsigned int now) {
    if (s_broadcastsStarted) return;

    for (std::size_t i = 1; i < s_stations.size(); ++i) {
        Station& station = s_stations[i];
        station.programQueue.clear();
        station.nextTrackIndex = 0;
        station.songsSinceAdvert = 0;
        station.nextAdvertAt = static_cast<unsigned int>(RandomInt(
            static_cast<int>(station.advertEveryMin), static_cast<int>(station.advertEveryMax)));
        station.timelineStarted = true;
        station.segmentActive = false;
        station.currentSegmentKind = SegmentKind::None;
        station.currentSegmentName.clear();
        station.currentFilename.clear();
        station.currentSegmentStartedAt = now;
        station.currentSegmentLengthMs = 0;
        station.currentItemVolume = 1.0f;

        if (!station.djIntro.empty()) {
            const Clip& intro = station.djIntro[static_cast<std::size_t>(RandomInt(0, static_cast<int>(station.djIntro.size()) - 1))];
            QueuedClip item;
            item.kind = SegmentKind::DjIntro;
            item.clip = intro;
            station.programQueue.push_back(std::move(item));
        }
        StartNextProgramItem(station, now);
        WriteLog("Broadcast started: " + station.shortName);
    }

    s_broadcastsStarted = true;
    WriteLog("All station broadcast timelines are now running independently");
}

bool RadioManager::BeginClip(Station& station, const Clip& clip, SegmentKind kind, unsigned int startTime) {
    if (clip.filename.empty() || clip.lengthMs == 0) return false;
    station.currentSegmentKind = kind;
    station.currentSegmentName = clip.name;
    station.currentFilename = clip.filename;
    station.currentItemVolume = clip.volume;
    station.currentSegmentLengthMs = clip.lengthMs;
    station.currentSegmentStartedAt = startTime;
    station.segmentActive = true;
    return true;
}

void RadioManager::StartNextProgramItem(Station& station, unsigned int startTime) {
    while (!station.programQueue.empty()) {
        QueuedClip item = std::move(station.programQueue.front());
        station.programQueue.pop_front();
        if (BeginClip(station, item.clip, item.kind, startTime)) return;
        // Missing/invalid items are skipped on the station's timeline.
    }
    StartCurrentTrack(station, startTime);
}

void RadioManager::StartCurrentTrack(Station& station, unsigned int startTime) {
    if (station.tracks.empty()) {
        station.segmentActive = false;
        station.currentSegmentKind = SegmentKind::None;
        station.currentFilename.clear();
        return;
    }

    // At the end of one complete playlist cycle, an optional station sign-off
    // is broadcast once before the next cycle. Tuning away does not trigger it.
    if (station.nextTrackIndex >= station.tracks.size()) {
        station.nextTrackIndex = 0;
        if (station.shuffleTracks) std::shuffle(station.tracks.begin(), station.tracks.end(), g_random);
        if (!station.djOutro.empty()) {
            const Clip& outro = station.djOutro[static_cast<std::size_t>(RandomInt(0, static_cast<int>(station.djOutro.size()) - 1))];
            if (BeginClip(station, outro, SegmentKind::DjOutro, startTime)) return;
        }
    }

    const std::size_t attempts = station.tracks.size();
    for (std::size_t attempt = 0; attempt < attempts; ++attempt) {
        if (station.nextTrackIndex >= station.tracks.size()) station.nextTrackIndex = 0;
        const Track& track = station.tracks[station.nextTrackIndex++];
        if (track.lengthMs == 0 || track.filename.empty()) continue;

        station.currentSegmentKind = SegmentKind::Track;
        station.currentSegmentName = track.name;
        station.currentFilename = track.filename;
        station.currentItemVolume = track.volume;
        station.currentSegmentLengthMs = track.lengthMs;
        station.currentSegmentStartedAt = startTime;
        station.segmentActive = true;
        return;
    }

    station.segmentActive = false;
    station.currentSegmentKind = SegmentKind::None;
    station.currentFilename.clear();
    WriteLog("Station has no playable tracks: " + station.shortName);
}

void RadioManager::BuildInterstitialQueue(Station& station) {
    ++station.songsSinceAdvert;
    const bool advertDue = !station.adverts.empty() && station.songsSinceAdvert >= station.nextAdvertAt;

    if (advertDue) {
        const unsigned int count = static_cast<unsigned int>(RandomInt(
            static_cast<int>(station.advertCountMin), static_cast<int>(station.advertCountMax)));
        for (unsigned int i = 0; i < count; ++i) {
            const Clip& clip = station.adverts[static_cast<std::size_t>(RandomInt(0, static_cast<int>(station.adverts.size()) - 1))];
            QueuedClip item; item.kind = SegmentKind::Advert; item.clip = clip;
            station.programQueue.push_back(std::move(item));
        }
        if (!station.jingles.empty()) {
            const Clip& clip = station.jingles[static_cast<std::size_t>(RandomInt(0, static_cast<int>(station.jingles.size()) - 1))];
            QueuedClip item; item.kind = SegmentKind::Jingle; item.clip = clip;
            station.programQueue.push_back(std::move(item));
        }
        station.songsSinceAdvert = 0;
        station.nextAdvertAt = static_cast<unsigned int>(RandomInt(
            static_cast<int>(station.advertEveryMin), static_cast<int>(station.advertEveryMax)));
        return;
    }

    const bool addDj = !station.djBetween.empty() && RandomChance(station.djChance);
    const bool addJingle = !station.jingles.empty() && RandomChance(station.jingleChance);
    if (addDj && addJingle && RandomChance(50)) {
        const Clip& jingle = station.jingles[static_cast<std::size_t>(RandomInt(0, static_cast<int>(station.jingles.size()) - 1))];
        QueuedClip jingleItem; jingleItem.kind = SegmentKind::Jingle; jingleItem.clip = jingle;
        station.programQueue.push_back(std::move(jingleItem));
        const Clip& dj = station.djBetween[static_cast<std::size_t>(RandomInt(0, static_cast<int>(station.djBetween.size()) - 1))];
        QueuedClip djItem; djItem.kind = SegmentKind::DjBetween; djItem.clip = dj;
        station.programQueue.push_back(std::move(djItem));
    } else {
        if (addDj) {
            const Clip& dj = station.djBetween[static_cast<std::size_t>(RandomInt(0, static_cast<int>(station.djBetween.size()) - 1))];
            QueuedClip item; item.kind = SegmentKind::DjBetween; item.clip = dj;
            station.programQueue.push_back(std::move(item));
        }
        if (addJingle) {
            const Clip& jingle = station.jingles[static_cast<std::size_t>(RandomInt(0, static_cast<int>(station.jingles.size()) - 1))];
            QueuedClip item; item.kind = SegmentKind::Jingle; item.clip = jingle;
            station.programQueue.push_back(std::move(item));
        }
    }
}

void RadioManager::FinishCurrentSegment(Station& station, unsigned int nextStartTime) {
    const SegmentKind finishedKind = station.currentSegmentKind;
    if (finishedKind == SegmentKind::Track) BuildInterstitialQueue(station);

    station.segmentActive = false;
    station.currentSegmentKind = SegmentKind::None;
    station.currentSegmentName.clear();
    station.currentFilename.clear();
    station.currentSegmentLengthMs = 0;
    StartNextProgramItem(station, nextStartTime);
}

void RadioManager::AdvanceStationTimeline(Station& station, unsigned int now) {
    if (!station.timelineStarted || !station.segmentActive) return;

    // Use unsigned elapsed time so the 32-bit game timer can wrap safely.
    // The limit prevents malformed zero-duration media from causing a loop.
    unsigned int transitions = 0;
    while (station.segmentActive && transitions < 128) {
        const unsigned int elapsed = now - station.currentSegmentStartedAt;
        if (station.currentSegmentLengthMs > 0 && elapsed < station.currentSegmentLengthMs) break;
        const unsigned int nextStart = station.currentSegmentStartedAt + station.currentSegmentLengthMs;
        FinishCurrentSegment(station, nextStart);
        ++transitions;
    }
    if (transitions >= 128) {
        WriteLog("Timeline catch-up limit reached for station " + station.shortName);
        station.currentSegmentStartedAt = now;
    }
}

float RadioManager::GetSegmentVolume(const Station& station) {
    float categoryVolume = s_masterVolume;
    if (station.currentSegmentKind == SegmentKind::Advert) categoryVolume *= s_advertVolume;
    else if (station.currentSegmentKind == SegmentKind::Jingle) categoryVolume *= s_jingleVolume;
    else if (station.currentSegmentKind == SegmentKind::DjIntro ||
             station.currentSegmentKind == SegmentKind::DjBetween ||
             station.currentSegmentKind == SegmentKind::DjOutro) categoryVolume *= s_djVolume;
    else categoryVolume *= s_musicVolume;

    // GTA SA stores the in-game Radio/Music volume slider in the menu manager
    // as a 0..127 value (m_nPrefsMusicVolume). Apply it live to every radio item.
    const unsigned int gameRadioVolumeRaw =
        static_cast<unsigned char>(FrontEndMenuManager.m_nPrefsMusicVolume);
    const float gameRadioVolume = ClampVolume(static_cast<float>(gameRadioVolumeRaw) / 127.0f);
    return ClampVolume(categoryVolume * station.currentItemVolume * gameRadioVolume);
}

bool RadioManager::IsPlayerInRadioVehicle() {
    return GetPlayerRadioVehicle() != nullptr;
}

bool RadioManager::IsGamePaused() {
    // CTimer pause flags alone are not sufficient for every frontend transition.
    // The menu manager flag is set while the pause/options menu is active.
    return s_gameAudioPauseLatched || s_menuDrawPauseLatched ||
           CTimer::m_UserPause || CTimer::m_CodePause ||
           FrontEndMenuManager.m_bMenuActive || FrontEndMenuManager.m_bSaveMenuActive;
}

void RadioManager::OnGamePauseAudio() {
    // Native GTA SA PauseAllSounds hook. Keep this latch set until the matching
    // ResumeAllSounds event arrives; render callbacks must not resume BASS in
    // the middle of the pause menu even if CTimer/menu flags are transient.
    if (!s_gameAudioPauseLatched) {
        s_gameAudioPauseLatched = true;
        WriteLog("Native game PauseAllSounds event received");
    }

    if (s_audioOutputActive && !s_audioOutputPaused) {
        g_audio.Pause();
        s_audioOutputPaused = true;
        WriteLog("CustomRadio BASS stream paused by native game audio event");
    }
}

void RadioManager::OnGameResumeAudio() {
    if (s_gameAudioPauseLatched) {
        s_gameAudioPauseLatched = false;
        WriteLog("Native game ResumeAllSounds event received; waiting for gameplay tick to resume radio");
    }
    // Do not resume BASS here: this hook runs BEFORE GTA resumes its own audio.
    // The next render/game tick calls SyncAudibleStation after pause flags clear.
}

void RadioManager::OnPauseMenuDraw() {
    // This callback is attached to CMenuManager's actual menu-drawing event.
    // Keep an independent latch until the gameplay script/process callback runs
    // again after the frontend has closed.
    if (!s_menuDrawPauseLatched) {
        s_menuDrawPauseLatched = true;
        WriteLog("Pause/frontend menu drawing event received");
    }

    if (s_audioOutputActive && !s_audioOutputPaused) {
        g_audio.Pause();
        s_audioOutputPaused = true;
        WriteLog("CustomRadio BASS stream paused by menu drawing event");
    }
}

void RadioManager::StopAudibleStream() {
    if (s_audioOutputActive || s_audioOutputPaused) g_audio.Stop();
    s_audioOutputActive = false;
    s_audioOutputPaused = false;
    s_gameAudioPauseLatched = false;
    s_menuDrawPauseLatched = false;
    s_audioStartFailed = false;
    s_audioStationIndex = -1;
    s_audioSegmentStartedAt = 0;
    s_audioFilename.clear();
}

void RadioManager::SyncAudibleStation(bool inVehicle, bool gamePaused) {
    if (gamePaused) {
        if (s_audioOutputActive && !s_audioOutputPaused) {
            g_audio.Pause();
            s_audioOutputPaused = true;
            WriteLog("Audible stream paused with the game pause menu");
        }
        return;
    }

    if (!inVehicle || s_currentStation <= 0 ||
        s_currentStation >= static_cast<int>(s_stations.size()) || !s_broadcastsStarted || !g_audio.IsReady()) {
        StopAudibleStream();
        return;
    }

    Station& station = s_stations[static_cast<std::size_t>(s_currentStation)];
    if (!station.segmentActive || station.currentFilename.empty()) {
        StopAudibleStream();
        return;
    }

    const bool sameSegment = (s_audioStationIndex == s_currentStation &&
        s_audioSegmentStartedAt == station.currentSegmentStartedAt &&
        s_audioFilename == station.currentFilename);
    const float volume = GetSegmentVolume(station);

    if (sameSegment && s_audioStartFailed) return;
    if (sameSegment && s_audioOutputActive) {
        // Keep the BASS channel synchronized with the game's Radio/Music slider
        // while it is playing, including after the slider was changed in pause menu.
        g_audio.SetVolume(volume);
        if (s_audioOutputPaused) {
            g_audio.Resume();
            s_audioOutputPaused = false;
            WriteLog("Audible stream resumed after game pause");
            return;
        }
        if (!g_audio.IsPlaying()) {
            // Recover if the output device stopped unexpectedly. The broadcast
            // position is reconstructed from the station clock, not from the
            // previous stream's start position.
            s_audioOutputActive = false;
        } else {
            return;
        }
    }

    StopAudibleStream();
    const unsigned int offsetMs = GameTimeMs() - station.currentSegmentStartedAt;
    const std::wstring fullPath = BuildRadioPath(s_gameDirectory, station.currentFilename);

    s_audioStationIndex = s_currentStation;
    s_audioSegmentStartedAt = station.currentSegmentStartedAt;
    s_audioFilename = station.currentFilename;
    if (g_audio.PlayFileAt(fullPath, volume, offsetMs)) {
        s_audioOutputActive = true;
        s_audioOutputPaused = false;
        WriteLog("Tuned to live broadcast " + station.shortName + " / " +
                 station.currentSegmentName + " at " + std::to_string(offsetMs) + " ms");
    } else {
        s_audioStartFailed = true;
        WriteLog("Could not join current broadcast item: " + station.currentFilename);
    }
}

void RadioManager::SetStation(int index) {
    if (s_stations.empty()) return;
    if (index < 0) index = static_cast<int>(s_stations.size()) - 1;
    if (index >= static_cast<int>(s_stations.size())) index = 0;

    s_selectedStation = index;
    s_previewUntil = GameTimeMs() + 2300;

    // Remember the selected station for this exact vehicle instance.
    if (CVehicle* vehicle = GetPlayerRadioVehicle()) {
        const std::uintptr_t key = reinterpret_cast<std::uintptr_t>(vehicle);
        VehicleRadioState state;
        state.modelId = static_cast<int>(vehicle->m_nModelIndex);
        state.stationIndex = index;
        g_vehicleRadioStates[key] = state;
        g_currentVehicleKey = key;
    }

    if (index == s_currentStation) return;

    const int previous = s_currentStation;
    s_currentStation = index;

    if (index <= 0) WriteLog("Tuned to RADIO OFF");
    else WriteLog("Tuned from station " +
        (previous >= 0 && previous < static_cast<int>(s_stations.size())
            ? s_stations[static_cast<std::size_t>(previous)].shortName : std::string("UNKNOWN")) +
        " to live station " + s_stations[static_cast<std::size_t>(index)].shortName);

    // No station is reset here. Each broadcast has its own clock and queue;
    // selecting a station simply tunes the receiver to its current live point.
    SyncAudibleStation(IsPlayerInRadioVehicle(), IsGamePaused());
}

void RadioManager::Process() {
    if (!s_initialized || s_stations.empty()) return;

    // processScriptsEvent is a gameplay callback. If it runs with all native
    // pause/menu flags cleared, the pause menu is no longer active.
    if (!CTimer::m_UserPause && !CTimer::m_CodePause &&
        !FrontEndMenuManager.m_bMenuActive && !FrontEndMenuManager.m_bSaveMenuActive) {
        s_menuDrawPauseLatched = false;
    }

    if (s_rwReady && s_iconsPending) LoadStationIcons();

    if (IsGamePaused()) {
        SyncAudibleStation(false, true);
        return;
    }

    if (!s_broadcastsStarted) {
        ProcessDurationProbe(2); // probe only a couple of media files per frame
        if (!s_broadcastsStarted) return;
    }

    const unsigned int now = GameTimeMs();
    for (std::size_t i = 1; i < s_stations.size(); ++i) {
        AdvanceStationTimeline(s_stations[i], now);
    }

    CVehicle* currentVehicle = GetPlayerRadioVehicle();
    const bool inVehicle = currentVehicle != nullptr;
    if (!currentVehicle) {
        // Keep the per-vehicle selections, but mark that the player is currently on foot.
        g_currentVehicleKey = 0;
    } else {
        const std::uintptr_t vehicleKey = reinterpret_cast<std::uintptr_t>(currentVehicle);
        const int modelId = static_cast<int>(currentVehicle->m_nModelIndex);

        // The game's built-in radio is disabled; CustomRadio owns the audio.
        currentVehicle->m_vehicleAudio.m_settings.m_nRadioID = static_cast<eRadioID>(0);

        if (vehicleKey != g_currentVehicleKey) {
            g_currentVehicleKey = vehicleKey;
            int stationToTune = -1;
            const auto saved = g_vehicleRadioStates.find(vehicleKey);
            if (saved != g_vehicleRadioStates.end() && saved->second.modelId == modelId &&
                saved->second.stationIndex >= 0 && saved->second.stationIndex < static_cast<int>(s_stations.size())) {
                stationToTune = saved->second.stationIndex;
                WriteLog("Restoring saved station for vehicle model " + std::to_string(modelId));
            } else {
                // Pick a random real station for this vehicle instance. Index 0 is
                // RADIO OFF, so it is deliberately excluded from the random range.
                if (s_stations.size() > 1) {
                    stationToTune = RandomInt(1, static_cast<int>(s_stations.size()) - 1);
                } else {
                    stationToTune = 0;
                }

                VehicleRadioState state;
                state.modelId = modelId;
                state.stationIndex = stationToTune;
                g_vehicleRadioStates[vehicleKey] = state;
                WriteLog("Randomly assigned station " + s_stations[static_cast<std::size_t>(stationToTune)].shortName +
                         " to new vehicle model " + std::to_string(modelId));
            }

            if (stationToTune != s_currentStation) SetStation(stationToTune);
        }
    }

    // All stations above were advanced, even when the player is not in a car
    // or is tuned to RADIO OFF. Only the selected station is audible in a car.
    SyncAudibleStation(inVehicle, false);
}

void RadioManager::LockCameraMouse() {
    if (s_cameraMouseLocked) return;
    s_previousMouseCameraEnabled = CCamera::m_bUseMouse3rdPerson;
    CCamera::m_bUseMouse3rdPerson = false;
    s_cameraMouseLocked = true;
}

void RadioManager::UnlockCameraMouse() {
    if (!s_cameraMouseLocked) return;
    CCamera::m_bUseMouse3rdPerson = s_previousMouseCameraEnabled;
    s_cameraMouseLocked = false;
}

void RadioManager::LoadStationIcons() {
    if (!s_rwReady || !s_initialized || !s_iconsPending) return;

    while (s_iconLoadIndex < s_stations.size()) {
        Station& station = s_stations[s_iconLoadIndex++];
        if (station.iconLoaded || station.iconFile.empty()) continue;

        const std::wstring widePath = BuildRadioPath(s_gameDirectory, station.iconFile);
        const std::string imagePath = NarrowPath(widePath);
        if (imagePath.empty()) {
            WriteLog("Invalid icon path for station " + station.shortName);
            return;
        }

        RwImage* image = RtPNGImageRead(imagePath.c_str());
        if (!image) {
            WriteLog("Could not load station PNG: " + station.iconFile + "; using text fallback");
            return;
        }

        if (image->width <= 0 || image->height <= 0 || image->width > 1024 || image->height > 1024) {
            RwImageDestroy(image);
            WriteLog("PNG dimensions out of range: " + station.iconFile);
            return;
        }

        RwInt32 width = 0, height = 0, depth = 0, rasterFormat = 0;
        if (!RwImageFindRasterFormat(image, rwRASTERTYPETEXTURE, &width, &height, &depth, &rasterFormat)) {
            RwImageDestroy(image);
            WriteLog("Could not find raster format for icon: " + station.iconFile);
            return;
        }

        RwRaster* raster = RwRasterCreate(width, height, depth, rasterFormat);
        if (!raster) {
            RwImageDestroy(image);
            WriteLog("Could not create raster for icon: " + station.iconFile);
            return;
        }

        if (!RwRasterSetFromImage(raster, image)) {
            RwRasterDestroy(raster);
            RwImageDestroy(image);
            WriteLog("Could not copy PNG pixels to raster: " + station.iconFile);
            return;
        }
        RwImageDestroy(image);

        RwTexture* texture = RwTextureCreate(raster);
        if (!texture) {
            RwRasterDestroy(raster);
            WriteLog("Could not create RenderWare texture for icon: " + station.iconFile);
            return;
        }

        station.iconSprite.m_pTexture = texture;
        station.iconLoaded = true;
        WriteLog("Loaded station icon: " + station.iconFile);
        return;
    }

    s_iconsPending = false;
    WriteLog("Station icon loading complete");
}

void RadioManager::ReleaseStationIcons() {
    for (Station& station : s_stations) {
        if (station.iconLoaded && station.iconSprite.m_pTexture) {
            station.iconSprite.Delete();
            station.iconSprite.m_pTexture = nullptr;
        }
        station.iconLoaded = false;
    }
    s_iconLoadIndex = 0;
    s_iconsPending = s_initialized;
}

void RadioManager::OnRenderWareInit() {
    s_rwReady = true;
    if (s_initialized) {
        s_iconLoadIndex = 0;
        s_iconsPending = true;
    }
}

void RadioManager::OnRenderWareShutdown() {
    UnlockCameraMouse();
    ReleaseStationIcons();
    s_rwReady = false;
}

void RadioManager::DrawCenteredLabel(const std::string& text, float x, float y,
                                     unsigned char r, unsigned char g, unsigned char b,
                                     unsigned char a, float scale) {
    CFont::SetFontStyle(1);
    CFont::SetScale(scale, scale * 1.65f);
    CFont::SetColor(CRGBA(r, g, b, a));
    CFont::SetBackground(false, false);
    CFont::SetJustify(false);
    CFont::SetOrientation(ALIGN_CENTER);
    CFont::SetDropShadowPosition(1);
    CFont::PrintString(x, y, text.c_str());
}

void RadioManager::DrawStationIcon(int index, float x, float y, float size, bool selected) {
    if (index < 0 || index >= static_cast<int>(s_stations.size())) return;

    const float sx = static_cast<float>(RsGlobal.maximumWidth) / 640.0f;
    const float sy = static_cast<float>(RsGlobal.maximumHeight) / 448.0f;
    const float half = size * 0.5f;
    Station& station = s_stations[static_cast<std::size_t>(index)];
    const float left = (x - half) * sx;
    const float top = (y - half) * sy;
    const float right = (x + half) * sx;
    const float bottom = (y + half) * sy;

    if (station.iconLoaded && station.iconSprite.m_pTexture) {
        if (selected) {
            DrawOutline(left - 3.0f, top - 3.0f, right + 3.0f, bottom + 3.0f,
                        CRGBA(230, 160, 68, 235), 2.0f);
        }
        station.iconSprite.Draw(left, top, size * sx, size * sy, CRGBA(255, 255, 255, 255));
        return;
    }

    const CRGBA backdrop = selected ? CRGBA(210, 135, 48, 235) : CRGBA(17, 26, 39, 220);
    CSprite2d::DrawRect(CRect(left, top, right, bottom), backdrop);
    std::string label = station.shortName;
    if (label.size() > 8) label.resize(8);
    DrawCenteredLabel(label, x, y - (selected ? 7.0f : 6.0f),
                      255, 255, 255, 255, selected ? 0.34f : 0.29f);
}

void RadioManager::DrawWheel() {
    if (s_stations.empty()) return;

    const float scaleX = static_cast<float>(RsGlobal.maximumWidth) / 640.0f;
    const float scaleY = static_cast<float>(RsGlobal.maximumHeight) / 448.0f;
    const float centerX = 320.0f;
    const float centerY = 224.0f;
    const float iconDistance = 166.0f;
    const std::size_t count = s_stations.size();
    const double twoPi = 6.28318530717958647692;

    CSprite2d::DrawRect(CRect((centerX - 112.0f) * scaleX, (centerY - 30.0f) * scaleY,
                              (centerX + 112.0f) * scaleX, (centerY + 36.0f) * scaleY),
                        CRGBA(5, 9, 15, 185));

    for (std::size_t i = 0; i < count; ++i) {
        const double angle = twoPi * static_cast<double>(i) / static_cast<double>(count);
        const float x = centerX + static_cast<float>(std::cos(angle)) * iconDistance;
        const float y = centerY + static_cast<float>(std::sin(angle)) * iconDistance;
        const bool selected = static_cast<int>(i) == s_selectedStation;
        DrawStationIcon(static_cast<int>(i), x, y, selected ? 76.0f : 58.0f, selected);
    }

    const Station& selectedStation = s_stations[static_cast<std::size_t>(s_selectedStation)];
    const bool disabled = (s_selectedStation == 0);
    const bool changing = (s_selectedStation != s_currentStation);
    const CRGBA nameColour = disabled ? CRGBA(255, 85, 85, 245)
                              : (changing ? CRGBA(255, 255, 255, 245) : CRGBA(255, 183, 61, 245));
    DrawCenteredLabel(selectedStation.displayName, centerX, 207.0f,
                      nameColour.r, nameColour.g, nameColour.b, nameColour.a, 0.48f);

    std::string stateText = disabled ? "RADIO OFF" : (changing ? "SELECT STATION" : "LIVE BROADCAST");
    DrawCenteredLabel(stateText, centerX, 234.0f, 190, 197, 208, 220, 0.25f);
    DrawCenteredLabel("MOVE MOUSE TO SELECT  |  RELEASE R TO CONFIRM",
                      centerX, 390.0f, 205, 211, 221, 225, 0.27f);
}

void RadioManager::OnRenderTick() {
    if (!s_initialized || s_stations.empty()) return;

    // drawingEvent runs in the main render loop while the frontend/pause menu
    // is visible. The normal script/HUD events may not run during that state,
    // so audio pause/resume is synchronized here as well.
    const bool paused = IsGamePaused();
    if (paused) {
        SyncAudibleStation(false, true);
        if (s_wheelOpen) {
            s_wheelOpen = false;
            s_selectorX = 0.0f;
            s_selectorY = 0.0f;
            UnlockCameraMouse();
            WriteLog("Radio wheel closed because pause/frontend menu opened");
        }
        return;
    }

    SyncAudibleStation(IsPlayerInRadioVehicle(), false);
}

void RadioManager::Draw() {
    if (!s_initialized || s_stations.empty()) return;

    // The draw callback may still run while the pause menu is open. Pause the
    // external BASS device here as a second line of defence; CTimer freezes the
    // independent broadcast clocks until gameplay resumes.
    if (IsGamePaused()) {
        SyncAudibleStation(false, true);
        if (s_wheelOpen) {
            s_wheelOpen = false;
            UnlockCameraMouse();
        }
        return;
    }

    const bool inVehicle = IsPlayerInRadioVehicle();
    if (!inVehicle) {
        if (s_wheelOpen) WriteLog("Radio wheel closed because player left vehicle");
        UnlockCameraMouse();
        s_wheelOpen = false;
        s_selectorX = 0.0f;
        s_selectorY = 0.0f;
        SyncAudibleStation(false, false);
        return;
    }

    const bool keyRDown = (GetAsyncKeyState('R') & 0x8000) != 0;
    const bool wheelUp = CPad::PCTempMouseControllerState.wheelUp;
    const bool wheelDown = CPad::PCTempMouseControllerState.wheelDown;

    if (keyRDown) {
        if (!s_wheelOpen) {
            s_wheelOpen = true;
            s_selectorX = 0.0f;
            s_selectorY = 0.0f;
            LockCameraMouse();
            WriteLog("Radio wheel opened; camera mouse input locked");
        }

        s_selectorX += CPad::PCTempMouseControllerState.x * 0.1f;
        s_selectorY -= CPad::PCTempMouseControllerState.y * 0.1f;
        const float selectorLimit = 240.0f;
        s_selectorX = std::max(-selectorLimit, std::min(selectorLimit, s_selectorX));
        s_selectorY = std::max(-selectorLimit, std::min(selectorLimit, s_selectorY));

        const float selectorLength = std::sqrt(s_selectorX * s_selectorX + s_selectorY * s_selectorY);
        if (selectorLength > 12.0f) {
            const float dx = s_selectorX / selectorLength;
            const float dy = s_selectorY / selectorLength;
            float bestDot = -2.0f;
            int picked = s_selectedStation;
            const double twoPi = 6.28318530717958647692;
            for (std::size_t i = 0; i < s_stations.size(); ++i) {
                const double angle = twoPi * static_cast<double>(i) / static_cast<double>(s_stations.size());
                const float ix = static_cast<float>(std::cos(angle));
                const float iy = static_cast<float>(std::sin(angle));
                const float dot = dx * ix + dy * iy;
                if (dot > bestDot) {
                    bestDot = dot;
                    picked = static_cast<int>(i);
                }
            }
            if (picked != s_selectedStation) {
                s_selectedStation = picked;
                s_previewUntil = GameTimeMs() + 2300;
            }
        }

        DrawWheel();
        return;
    }

    if (s_wheelOpen) {
        s_wheelOpen = false;
        s_selectorX = 0.0f;
        s_selectorY = 0.0f;
        UnlockCameraMouse();
        WriteLog("Radio wheel closed; camera mouse input restored");
        SetStation(s_selectedStation);
    } else if (wheelUp || wheelDown) {
        const int direction = wheelDown ? 1 : -1;
        s_selectedStation += direction;
        if (s_selectedStation < 0) s_selectedStation = static_cast<int>(s_stations.size()) - 1;
        if (s_selectedStation >= static_cast<int>(s_stations.size())) s_selectedStation = 0;
        SetStation(s_selectedStation);
    }

    if (GameTimeMs() < s_previewUntil && s_currentStation >= 0 &&
        s_currentStation < static_cast<int>(s_stations.size())) {
        const int count = static_cast<int>(s_stations.size());
        const int current = s_currentStation;
        const int previous = (current + count - 1) % count;
        const int next = (current + 1) % count;
        DrawStationIcon(previous, 320.0f - 76.0f, 45.0f, 38.0f, false);
        DrawStationIcon(current, 320.0f, 39.0f, 52.0f, true);
        DrawStationIcon(next, 320.0f + 76.0f, 45.0f, 38.0f, false);
        DrawCenteredLabel(s_stations[static_cast<std::size_t>(current)].displayName,
                          320.0f, 77.0f, 255, 255, 255, 245, 0.34f);
    }
}

void RadioManager::Init() {
    if (s_initialized) return;
    s_gameDirectory = GetGameDirectory();
    if (!LoadStations()) return;

    if (!g_audio.Initialize(s_gameDirectory)) {
        WriteLog("Could not load bass.dll or initialize BASS. Place the 32-bit bass.dll in the GTA SA folder.");
    }

    s_currentStation = 0;
    s_selectedStation = 0;
    g_vehicleRadioStates.clear();
    g_currentVehicleKey = 0;
    s_wheelOpen = false;
    s_audioOutputActive = false;
    s_audioOutputPaused = false;
    s_audioStartFailed = false;
    s_audioStationIndex = -1;
    s_audioSegmentStartedAt = 0;
    s_audioFilename.clear();
    s_broadcastsStarted = false;
    s_previewUntil = 0;
    s_selectorX = 0.0f;
    s_selectorY = 0.0f;
    s_initialized = true;
    if (s_rwReady) {
        s_iconLoadIndex = 0;
        s_iconsPending = true;
    }

    PrepareDurationProbe();
    if (s_durationProbe.empty()) InitializeStationBroadcasts(GameTimeMs());
}

void RadioManager::Shutdown() {
    s_gameAudioPauseLatched = false;
    s_menuDrawPauseLatched = false;
    UnlockCameraMouse();
    StopAudibleStream();
    ReleaseStationIcons();
    g_audio.Shutdown();
    s_durationProbe.clear();
    s_durationProbeIndex = 0;
    s_stations.clear();
    g_vehicleRadioStates.clear();
    g_currentVehicleKey = 0;
    s_broadcastsStarted = false;
    s_initialized = false;
    s_iconsPending = false;
    s_iconLoadIndex = 0;
    s_wheelOpen = false;
}
