#include "BassAudio.h"

#include <cmath>

namespace {
constexpr DWORD BASS_ATTRIB_VOL = 2;
constexpr DWORD BASS_ACTIVE_PLAYING = 1;
constexpr DWORD BASS_ACTIVE_STALLED = 2;
constexpr DWORD BASS_ACTIVE_PAUSED = 3;
constexpr DWORD BASS_UNICODE = 0x80000000u;
constexpr DWORD BASS_STREAM_PRESCAN = 0x20000u;
constexpr DWORD BASS_POS_BYTE = 0;
constexpr unsigned long long BASS_QWORD_ERROR = ~0ULL;

std::wstring JoinPath(const std::wstring& left, const wchar_t* right) {
    if (left.empty()) return right;
    const wchar_t last = left.back();
    return left + ((last == L'\\' || last == L'/') ? L"" : L"\\") + right;
}
}

bool BassAudio::Initialize(const std::wstring& gameDirectory) {
    if (m_ready) return true;

    const std::wstring bassPath = JoinPath(gameDirectory, L"bass.dll");
    m_module = LoadLibraryW(bassPath.c_str());
    if (!m_module) return false;

    m_init = reinterpret_cast<FnBassInit>(GetProcAddress(m_module, "BASS_Init"));
    m_free = reinterpret_cast<FnBassFree>(GetProcAddress(m_module, "BASS_Free"));
    m_streamCreateFile = reinterpret_cast<FnStreamCreateFile>(GetProcAddress(m_module, "BASS_StreamCreateFile"));
    m_streamFree = reinterpret_cast<FnStreamFree>(GetProcAddress(m_module, "BASS_StreamFree"));
    m_channelPlay = reinterpret_cast<FnChannelPlay>(GetProcAddress(m_module, "BASS_ChannelPlay"));
    m_channelStop = reinterpret_cast<FnChannelStop>(GetProcAddress(m_module, "BASS_ChannelStop"));
    m_channelPause = reinterpret_cast<FnChannelPause>(GetProcAddress(m_module, "BASS_ChannelPause"));
    m_channelIsActive = reinterpret_cast<FnChannelIsActive>(GetProcAddress(m_module, "BASS_ChannelIsActive"));
    m_channelSetAttribute = reinterpret_cast<FnChannelSetAttribute>(GetProcAddress(m_module, "BASS_ChannelSetAttribute"));
    m_channelGetLength = reinterpret_cast<FnChannelGetLength>(GetProcAddress(m_module, "BASS_ChannelGetLength"));
    m_channelBytes2Seconds = reinterpret_cast<FnChannelBytes2Seconds>(GetProcAddress(m_module, "BASS_ChannelBytes2Seconds"));
    m_channelSeconds2Bytes = reinterpret_cast<FnChannelSeconds2Bytes>(GetProcAddress(m_module, "BASS_ChannelSeconds2Bytes"));
    m_channelSetPosition = reinterpret_cast<FnChannelSetPosition>(GetProcAddress(m_module, "BASS_ChannelSetPosition"));

    if (!m_init || !m_free || !m_streamCreateFile || !m_streamFree || !m_channelPlay ||
        !m_channelStop || !m_channelPause || !m_channelIsActive || !m_channelSetAttribute ||
        !m_channelGetLength || !m_channelBytes2Seconds || !m_channelSeconds2Bytes || !m_channelSetPosition) {
        FreeLibrary(m_module);
        m_module = nullptr;
        return false;
    }

    if (!m_init(-1, 44100, 0, GetForegroundWindow(), nullptr)) {
        FreeLibrary(m_module);
        m_module = nullptr;
        return false;
    }

    m_initializedByUs = true;
    m_ready = true;
    return true;
}

bool BassAudio::GetFileDurationMs(const std::wstring& filePath, unsigned int& durationMs) {
    durationMs = 0;
    if (!m_ready) return false;

    const HSTREAM stream = m_streamCreateFile(FALSE, filePath.c_str(), 0, 0,
                                               BASS_UNICODE | BASS_STREAM_PRESCAN);
    if (!stream) return false;

    const QWORD bytes = m_channelGetLength(stream, BASS_POS_BYTE);
    bool ok = false;
    if (bytes != BASS_QWORD_ERROR) {
        const double seconds = m_channelBytes2Seconds(stream, bytes);
        if (seconds > 0.0 && seconds < 86400.0) {
            durationMs = static_cast<unsigned int>(seconds * 1000.0 + 0.5);
            ok = durationMs > 0;
        }
    }

    m_streamFree(stream);
    return ok;
}

bool BassAudio::PlayFileAt(const std::wstring& filePath, float volume, unsigned int offsetMs) {
    if (!m_ready) return false;
    Stop();

    m_stream = m_streamCreateFile(FALSE, filePath.c_str(), 0, 0, BASS_UNICODE | BASS_STREAM_PRESCAN);
    if (!m_stream) return false;

    if (volume < 0.0f) volume = 0.0f;
    if (volume > 1.0f) volume = 1.0f;
    m_channelSetAttribute(m_stream, BASS_ATTRIB_VOL, volume);

    if (offsetMs > 0) {
        const QWORD lengthBytes = m_channelGetLength(m_stream, BASS_POS_BYTE);
        if (lengthBytes != BASS_QWORD_ERROR) {
            const double lengthSeconds = m_channelBytes2Seconds(m_stream, lengthBytes);
            if (lengthSeconds > 0.0) {
                const double requestedSeconds = static_cast<double>(offsetMs) / 1000.0;
                const double safeSeconds = std::fmod(requestedSeconds, lengthSeconds);
                const QWORD bytePosition = m_channelSeconds2Bytes(m_stream, safeSeconds);
                if (bytePosition != BASS_QWORD_ERROR &&
                    !m_channelSetPosition(m_stream, bytePosition, BASS_POS_BYTE)) {
                    Stop();
                    return false;
                }
            }
        }
    }

    if (!m_channelPlay(m_stream, FALSE)) {
        Stop();
        return false;
    }
    return true;
}

void BassAudio::Stop() {
    if (!m_stream) return;
    if (m_channelStop) m_channelStop(m_stream);
    if (m_streamFree) m_streamFree(m_stream);
    m_stream = 0;
}

void BassAudio::SetVolume(float volume) {
    if (!m_ready || !m_stream || !m_channelSetAttribute) return;
    if (volume < 0.0f) volume = 0.0f;
    if (volume > 1.0f) volume = 1.0f;
    m_channelSetAttribute(m_stream, BASS_ATTRIB_VOL, volume);
}

void BassAudio::Pause() {
    if (m_ready && m_stream && m_channelPause) m_channelPause(m_stream);
}

void BassAudio::Resume() {
    if (m_ready && m_stream && m_channelPlay) m_channelPlay(m_stream, FALSE);
}

bool BassAudio::IsPlaying() const {
    if (!m_ready || !m_stream || !m_channelIsActive) return false;
    const DWORD state = m_channelIsActive(m_stream);
    return state == BASS_ACTIVE_PLAYING || state == BASS_ACTIVE_STALLED || state == BASS_ACTIVE_PAUSED;
}

void BassAudio::Shutdown() {
    Stop();
    if (m_initializedByUs && m_free) m_free();
    m_initializedByUs = false;
    m_ready = false;
    if (m_module) FreeLibrary(m_module);
    m_module = nullptr;
}
