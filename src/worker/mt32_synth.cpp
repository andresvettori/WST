#include "mt32_synth.h"

#include "midi_stream.h"

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <vector>

#include "c_interface/c_interface.h"

namespace wst {

struct Mt32Synth::Impl {
    HMODULE dll = nullptr;
    mt32emu_context ctx = nullptr;
    bool open = false;
    MidiStreamParser parser;
    std::vector<std::int16_t> tmp;

    decltype(&mt32emu_create_context) createContext = nullptr;
    decltype(&mt32emu_free_context) freeContext = nullptr;
    decltype(&mt32emu_add_rom_file) addRomFile = nullptr;
    decltype(&mt32emu_set_stereo_output_samplerate) setRate = nullptr;
    decltype(&mt32emu_open_synth) openSynth = nullptr;
    decltype(&mt32emu_close_synth) closeSynth = nullptr;
    decltype(&mt32emu_play_msg) playMsg = nullptr;
    decltype(&mt32emu_play_sysex) playSysex = nullptr;
    decltype(&mt32emu_render_bit16s) render = nullptr;

    template <class F> bool sym(F& f, const char* name) { f = reinterpret_cast<F>(GetProcAddress(dll, name)); return f != nullptr; }
    ~Impl() {
        if (ctx) { if (open && closeSynth) closeSynth(ctx); if (freeContext) freeContext(ctx); }
        if (dll) FreeLibrary(dll);
    }
};

Mt32Synth::Mt32Synth() : p_(new Impl) {}
Mt32Synth::~Mt32Synth() = default;
bool Mt32Synth::ok() const { return p_->open; }

std::string Mt32Synth::open(const std::string& romDir, unsigned sampleRate) {
    namespace fs = std::filesystem;
    Impl& d = *p_;
    if (d.open) return "MT-32: already open";
    // mt32emu.dll sits next to the worker
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const fs::path dllPath = fs::path(exe).parent_path() / L"mt32emu-2.dll";
    d.dll = LoadLibraryW(dllPath.c_str());
    if (!d.dll) return "MT-32: mt32emu-2.dll not found next to the program";
    if (!(d.sym(d.createContext, "mt32emu_create_context") && d.sym(d.freeContext, "mt32emu_free_context") && d.sym(d.addRomFile, "mt32emu_add_rom_file") &&
          d.sym(d.setRate, "mt32emu_set_stereo_output_samplerate") && d.sym(d.openSynth, "mt32emu_open_synth") && d.sym(d.closeSynth, "mt32emu_close_synth") &&
          d.sym(d.playMsg, "mt32emu_play_msg") && d.sym(d.playSysex, "mt32emu_play_sysex") && d.sym(d.render, "mt32emu_render_bit16s")))
        return "MT-32: mt32emu-2.dll does not have the expected functions";
    std::error_code ec;
    if (romDir.empty() || !fs::is_directory(romDir, ec)) return "MT-32: set midi.mt32Roms to the folder with the MT-32 control and PCM ROM files";
    mt32emu_report_handler_i none{};                                         // no callbacks
    d.ctx = d.createContext(none, nullptr);
    if (!d.ctx) return "MT-32: cannot create the synthesizer";
    unsigned added = 0;
    for (const auto& e : fs::directory_iterator(romDir, ec)) {
        if (!e.is_regular_file(ec) || e.file_size(ec) > (2u << 20)) continue;
        if (d.addRomFile(d.ctx, e.path().string().c_str()) > 0) ++added;
    }
    d.setRate(d.ctx, double(sampleRate));
    const mt32emu_return_code rc = d.openSynth(d.ctx);
    if (rc != MT32EMU_RC_OK) return std::string("MT-32: ") + (rc == MT32EMU_RC_MISSING_ROMS ? "missing ROMs (need a control ROM and a PCM ROM, " + std::to_string(added) + " recognised in the folder)" : "cannot open the synthesizer (" + std::to_string(int(rc)) + ")");
    d.open = true;
    d.parser.onShort = [&d](std::uint8_t st, std::uint8_t a, std::uint8_t b) {
        if (st >= 0xF0) return;                                              // system messages other than SysEx do not exist for the MT-32
        d.playMsg(d.ctx, mt32emu_bit32u(st) | (mt32emu_bit32u(a) << 8) | (mt32emu_bit32u(b) << 16));
    };
    d.parser.onSysex = [&d](const std::vector<std::uint8_t>& s) { d.playSysex(d.ctx, s.data(), mt32emu_bit32u(s.size())); };
    return "MT-32: Munt synthesizer ready (" + std::to_string(added) + " ROM files recognised)";
}

void Mt32Synth::sendByte(std::uint8_t b) { if (p_->open) p_->parser.push(b); }

void Mt32Synth::mixInto(std::int16_t* stereo, std::size_t frames) {
    Impl& d = *p_;
    if (!d.open || !frames) return;
    d.tmp.resize(frames * 2);
    d.render(d.ctx, d.tmp.data(), mt32emu_bit32u(frames));
    for (std::size_t i = 0; i < frames * 2; ++i) stereo[i] = std::int16_t(std::clamp(int(stereo[i]) + int(d.tmp[i]), -32768, 32767));
}

}
