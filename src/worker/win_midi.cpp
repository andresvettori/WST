#define NOMINMAX
#include "win_midi.h"
#include "midi_stream.h"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <deque>

namespace wst {

namespace {

std::string lower(std::string s) { for (auto& c : s) c = char(std::tolower((unsigned char)c)); return s; }

std::string narrowW(const wchar_t* w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, 0);
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

// A device index for `spec`: -1 not found. For output "default" is MIDI_MAPPER (the Windows choice).
int findDevice(const std::string& spec, bool input) {
    const UINT n = input ? midiInGetNumDevs() : midiOutGetNumDevs();
    const std::string want = lower(spec);
    bool digits = !want.empty();
    for (char c : want) if (!std::isdigit((unsigned char)c)) digits = false;
    if (digits) { const unsigned i = unsigned(std::stoul(want)); return i < n ? int(i) : -1; }
    for (UINT i = 0; i < n; ++i) {
        std::string name;
        if (input) { MIDIINCAPSW c{}; if (midiInGetDevCapsW(i, &c, sizeof c) == MMSYSERR_NOERROR) name = narrowW(c.szPname); }
        else { MIDIOUTCAPSW c{}; if (midiOutGetDevCapsW(i, &c, sizeof c) == MMSYSERR_NOERROR) name = narrowW(c.szPname); }
        if (lower(name).find(want) != std::string::npos) return int(i);
    }
    return -1;
}

}

std::vector<std::string> midiDevices(bool input) {
    std::vector<std::string> v;
    const UINT n = input ? midiInGetNumDevs() : midiOutGetNumDevs();
    for (UINT i = 0; i < n; ++i) {
        if (input) { MIDIINCAPSW c{}; v.push_back(midiInGetDevCapsW(i, &c, sizeof c) == MMSYSERR_NOERROR ? narrowW(c.szPname) : "?"); }
        else { MIDIOUTCAPSW c{}; v.push_back(midiOutGetDevCapsW(i, &c, sizeof c) == MMSYSERR_NOERROR ? narrowW(c.szPname) : "?"); }
    }
    return v;
}

struct WinMidi::Impl {
    // output
    bool outWanted = false;
    int outDevice = MIDI_MAPPER;
    HMIDIOUT out = nullptr;
    bool outFailed = false;
    MidiStreamParser parser;
    struct Long { MIDIHDR h{}; std::vector<char> data; };
    std::deque<std::unique_ptr<Long>> longs;
    // input
    HMIDIIN in = nullptr;
    std::function<void(std::uint8_t)> rx;
    MIDIHDR inHdr[4]{};
    char inBuf[4][1024]{};
    std::uint8_t inRunning = 0;

    void reap(bool all) {
        while (!longs.empty() && (all || (longs.front()->h.dwFlags & MHDR_DONE))) {
            midiOutUnprepareHeader(out, &longs.front()->h, sizeof(MIDIHDR));
            longs.pop_front();
        }
    }
    bool ensureOut() {
        if (out) return true;
        if (!outWanted || outFailed) return false;
        if (midiOutOpen(&out, UINT(outDevice), 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { out = nullptr; outFailed = true; std::fprintf(stderr, "MIDI: cannot open the output device\n"); return false; }
        std::fprintf(stderr, "MIDI: output opened\n");
        return true;
    }
    void shortMsg(std::uint8_t a, std::uint8_t b, std::uint8_t c) {
        if (ensureOut()) midiOutShortMsg(out, DWORD(a) | (DWORD(b) << 8) | (DWORD(c) << 16));
    }
    void flushSysex(const std::vector<std::uint8_t>& sysex) {
        if (!ensureOut() || sysex.empty()) return;
        reap(false);
        auto l = std::make_unique<Long>();
        l->data.assign(sysex.begin(), sysex.end());
        l->h.lpData = l->data.data(); l->h.dwBufferLength = DWORD(l->data.size()); l->h.dwBytesRecorded = l->h.dwBufferLength;
        if (midiOutPrepareHeader(out, &l->h, sizeof(MIDIHDR)) == MMSYSERR_NOERROR) {
            if (midiOutLongMsg(out, &l->h, sizeof(MIDIHDR)) == MMSYSERR_NOERROR) longs.push_back(std::move(l));
            else midiOutUnprepareHeader(out, &l->h, sizeof(MIDIHDR));
        }
    }
    Impl() {
        parser.onShort = [this](std::uint8_t a, std::uint8_t b, std::uint8_t c) { shortMsg(a, b, c); };
        parser.onSysex = [this](const std::vector<std::uint8_t>& v) { flushSysex(v); };
    }
    static void CALLBACK inProc(HMIDIIN h, UINT m, DWORD_PTR inst, DWORD_PTR p1, DWORD_PTR) {
        Impl* s = reinterpret_cast<Impl*>(inst);
        if (m == MIM_DATA) {
            const std::uint8_t st = std::uint8_t(p1 & 0xFF);
            const int n = MidiStreamParser::dataLen(st);
            s->rx(st);
            if (n >= 1) s->rx(std::uint8_t((p1 >> 8) & 0xFF));
            if (n >= 2) s->rx(std::uint8_t((p1 >> 16) & 0xFF));
        } else if (m == MIM_LONGDATA) {
            MIDIHDR* hd = reinterpret_cast<MIDIHDR*>(p1);
            for (DWORD i = 0; i < hd->dwBytesRecorded; ++i) s->rx(std::uint8_t(hd->lpData[i]));
            if (s->in) midiInAddBuffer(h, hd, sizeof(MIDIHDR));
        }
    }
};

WinMidi::WinMidi() : p_(new Impl) {}

WinMidi::~WinMidi() {
    Impl& s = *p_;
    if (s.in) {
        HMIDIIN h = s.in; s.in = nullptr;
        midiInStop(h); midiInReset(h);
        for (auto& hd : s.inHdr) midiInUnprepareHeader(h, &hd, sizeof(MIDIHDR));
        midiInClose(h);
    }
    if (s.out) {
        midiOutReset(s.out);
        s.reap(true);
        midiOutClose(s.out);
    }
}

std::string WinMidi::configureOut(const std::string& spec) {
    Impl& s = *p_;
    const std::string l = lower(spec);
    if (l == "none" || l == "off" || l.empty()) { s.outWanted = false; return "MIDI out: off"; }
    if (l == "default") { s.outWanted = true; s.outDevice = MIDI_MAPPER; return "MIDI out: Windows default device (opens when the guest sends MIDI)"; }
    const int d = findDevice(spec, false);
    if (d < 0) { s.outWanted = false; return "MIDI out: no device matches '" + spec + "'"; }
    s.outWanted = true; s.outDevice = d;
    return "MIDI out: " + midiDevices(false)[size_t(d)] + " (opens when the guest sends MIDI)";
}

std::string WinMidi::configureIn(const std::string& spec, std::function<void(std::uint8_t)> rx) {
    Impl& s = *p_;
    const std::string l = lower(spec);
    if (l == "none" || l == "off" || l.empty()) return "MIDI in: off";
    const int d = l == "default" ? 0 : findDevice(spec, true);
    if (d < 0 || UINT(d) >= midiInGetNumDevs()) return "MIDI in: no device matches '" + spec + "'";
    s.rx = std::move(rx);
    HMIDIIN h = nullptr;
    if (midiInOpen(&h, UINT(d), reinterpret_cast<DWORD_PTR>(&Impl::inProc), reinterpret_cast<DWORD_PTR>(&s), CALLBACK_FUNCTION) != MMSYSERR_NOERROR)
        return "MIDI in: cannot open " + midiDevices(true)[size_t(d)] + " (in use?)";
    for (int i = 0; i < 4; ++i) {
        s.inHdr[i].lpData = s.inBuf[i]; s.inHdr[i].dwBufferLength = sizeof s.inBuf[i];
        midiInPrepareHeader(h, &s.inHdr[i], sizeof(MIDIHDR));
        midiInAddBuffer(h, &s.inHdr[i], sizeof(MIDIHDR));
    }
    s.in = h;
    midiInStart(h);
    return "MIDI in: " + midiDevices(true)[size_t(d)];
}

void WinMidi::sendByte(std::uint8_t b) { p_->parser.push(b); }

}
