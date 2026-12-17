#pragma once

#include <Windows.h>
#include <string>

class BassAudio {
public:
    bool Initialize(const std::wstring& gameDirectory);
    void Shutdown();
    bool IsReady() const { return m_ready; }

    // Starts a stream at a time offset in milliseconds. This lets a listener
    // join a station's already-running broadcast instead of restarting a song.
    bool PlayFileAt(const std::wstring& filePath, float volume, unsigned int offsetMs);
    bool GetFileDurationMs(const std::wstring& filePath, unsigned int& durationMs);
    void Stop();
    void SetVolume(float volume);
    void Pause();
    void Resume();
    bool IsPlaying() const;

private:
    using HSTREAM = DWORD;
    using QWORD = unsigned long long;
    using FnBassInit = BOOL (WINAPI*)(int, DWORD, DWORD, HWND, const GUID*);
    using FnBassFree = BOOL (WINAPI*)();
    using FnStreamCreateFile = HSTREAM (WINAPI*)(BOOL, const void*, QWORD, QWORD, DWORD);
    using FnStreamFree = BOOL (WINAPI*)(HSTREAM);
    using FnChannelPlay = BOOL (WINAPI*)(DWORD, BOOL);
    using FnChannelStop = BOOL (WINAPI*)(DWORD);
    using FnChannelPause = BOOL (WINAPI*)(DWORD);
    using FnChannelIsActive = DWORD (WINAPI*)(DWORD);
    using FnChannelSetAttribute = BOOL (WINAPI*)(DWORD, DWORD, float);
    using FnChannelGetLength = QWORD (WINAPI*)(DWORD, DWORD);
    using FnChannelBytes2Seconds = double (WINAPI*)(DWORD, QWORD);
    using FnChannelSeconds2Bytes = QWORD (WINAPI*)(DWORD, double);
    using FnChannelSetPosition = BOOL (WINAPI*)(DWORD, QWORD, DWORD);

    HMODULE m_module = nullptr;
    HSTREAM m_stream = 0;
    bool m_ready = false;
    bool m_initializedByUs = false;

    FnBassInit m_init = nullptr;
    FnBassFree m_free = nullptr;
    FnStreamCreateFile m_streamCreateFile = nullptr;
    FnStreamFree m_streamFree = nullptr;
    FnChannelPlay m_channelPlay = nullptr;
    FnChannelStop m_channelStop = nullptr;
    FnChannelPause m_channelPause = nullptr;
    FnChannelIsActive m_channelIsActive = nullptr;
    FnChannelSetAttribute m_channelSetAttribute = nullptr;
    FnChannelGetLength m_channelGetLength = nullptr;
    FnChannelBytes2Seconds m_channelBytes2Seconds = nullptr;
    FnChannelSeconds2Bytes m_channelSeconds2Bytes = nullptr;
    FnChannelSetPosition m_channelSetPosition = nullptr;
};
