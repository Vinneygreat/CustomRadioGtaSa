#pragma once

#include <string>
#include <vector>
#include <deque>
#include <cstddef>
#include "CSprite2d.h"

class RadioManager {
public:
    static void Init();
    static void Process();
    static void Draw();
    // Runs from the general render loop, including frames where the pause menu is open.
    static void OnRenderTick();
    // Called directly by GTA SA native PauseAllSounds/ResumeAllSounds hooks.
    static void OnGamePauseAudio();
    static void OnGameResumeAudio();
    // Fallback called by Plugin-SDK menuDrawingEvent while the frontend is drawn.
    static void OnPauseMenuDraw();
    static void Shutdown();
    static void OnRenderWareInit();
    static void OnRenderWareShutdown();

private:
    enum class SegmentKind {
        None,
        Track,
        DjIntro,
        DjBetween,
        DjOutro,
        Advert,
        Jingle
    };

    struct Track {
        std::string name;
        std::string filename; // relative to data/radio
        float volume = 1.0f;
        unsigned int lengthMs = 0;
    };

    struct Clip {
        std::string name;
        std::string filename; // relative to data/radio
        float volume = 1.0f;
        unsigned int lengthMs = 0;
    };

    struct QueuedClip {
        SegmentKind kind = SegmentKind::None;
        Clip clip;
    };

    // Each station owns its own broadcast clock and program queue. It keeps
    // progressing even while the player is tuned to another station or is out
    // of a vehicle. Only the currently selected station is sent to the speakers.
    struct Station {
        std::string shortName;
        std::string displayName;
        std::string iconFile;
        CSprite2d iconSprite;
        bool iconLoaded = false;

        std::vector<Track> tracks;
        std::vector<Clip> djIntro;
        std::vector<Clip> djBetween;
        std::vector<Clip> djOutro;
        std::vector<Clip> adverts;
        std::vector<Clip> jingles;

        std::deque<QueuedClip> programQueue;
        std::size_t nextTrackIndex = 0;
        unsigned int songsSinceAdvert = 0;
        unsigned int nextAdvertAt = 3;
        unsigned int advertEveryMin = 2;
        unsigned int advertEveryMax = 4;
        unsigned int advertCountMin = 1;
        unsigned int advertCountMax = 2;
        unsigned int djChance = 35;
        unsigned int jingleChance = 30;
        bool shuffleTracks = true;

        bool timelineStarted = false;
        bool segmentActive = false;
        SegmentKind currentSegmentKind = SegmentKind::None;
        std::string currentSegmentName;
        std::string currentFilename;
        float currentItemVolume = 1.0f;
        unsigned int currentSegmentStartedAt = 0;
        unsigned int currentSegmentLengthMs = 0;
    };

    struct DurationProbeEntry {
        const std::string* filename = nullptr;
        unsigned int* lengthMs = nullptr;
    };

    static bool LoadStations();
    static void PrepareDurationProbe();
    static void ProcessDurationProbe(unsigned int maxFilesPerTick);
    static void InitializeStationBroadcasts(unsigned int now);
    static void AdvanceStationTimeline(Station& station, unsigned int now);
    static void StartNextProgramItem(Station& station, unsigned int startTime);
    static void StartCurrentTrack(Station& station, unsigned int startTime);
    static void BuildInterstitialQueue(Station& station);
    static void FinishCurrentSegment(Station& station, unsigned int nextStartTime);
    static bool BeginClip(Station& station, const Clip& clip, SegmentKind kind, unsigned int startTime);
    static void SetStation(int index);
    static bool IsPlayerInRadioVehicle();
    static bool IsGamePaused();
    static void SyncAudibleStation(bool inVehicle, bool gamePaused);
    static void StopAudibleStream();
    static float GetSegmentVolume(const Station& station);

    static void DrawWheel();
    static void DrawStationIcon(int index, float x, float y, float size, bool selected);
    static void LoadStationIcons();
    static void ReleaseStationIcons();
    static void LockCameraMouse();
    static void UnlockCameraMouse();
    static void DrawCenteredLabel(const std::string& text, float x, float y,
                                  unsigned char r, unsigned char g, unsigned char b,
                                  unsigned char a, float scale = 0.45f);
    static void WriteLog(const std::string& message);

    static std::vector<Station> s_stations;
    static std::vector<DurationProbeEntry> s_durationProbe;
    static std::size_t s_durationProbeIndex;
    static int s_currentStation;
    static int s_selectedStation;
    static bool s_initialized;
    static bool s_broadcastsStarted;
    static bool s_wheelOpen;
    static bool s_rwReady;
    static bool s_iconsPending;
    static std::size_t s_iconLoadIndex;
    static bool s_cameraMouseLocked;
    static bool s_previousMouseCameraEnabled;
    static unsigned int s_previewUntil;
    static std::wstring s_gameDirectory;
    static float s_selectorX;
    static float s_selectorY;
    static float s_masterVolume;
    static float s_musicVolume;
    static float s_djVolume;
    static float s_advertVolume;
    static float s_jingleVolume;

    static bool s_audioOutputActive;
    static bool s_audioOutputPaused;
    // Latched by the game audio pause/resume events. This prevents a render
    // callback from accidentally restarting BASS while the pause menu is open.
    static bool s_gameAudioPauseLatched;
    static bool s_menuDrawPauseLatched;
    static bool s_audioStartFailed;
    static int s_audioStationIndex;
    static unsigned int s_audioSegmentStartedAt;
    static std::string s_audioFilename;
};
