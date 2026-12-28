// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the mpc-vst-liminal-hz contributors
// plugin_test.cpp <plugin.so> <wavs dir (make_test_wavs.py)> -- the plugin as MPC's host uses it, on a made-up
// /media (MPCNAM_MEDIA): reverbs/ folders, browsing and packs, mono/stereo/broken IRs, the reverb itself, Length,
// projects (also from a moved card), TONE3000 against tools/t3k_mock.py (when MPCNAM_T3K_API is set), browsing
// while audio runs on another thread, and closing.
#include <dlfcn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <random>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <thread>
#include <vector>
namespace fs = std::filesystem;
struct AEffect;
typedef intptr_t (*hostcb)(AEffect*, int32_t, int32_t, intptr_t, void*, float);
struct AEffect {
  int32_t magic; intptr_t (*d)(AEffect*, int32_t, int32_t, intptr_t, void*, float); void* p;
  void (*setP)(AEffect*, int32_t, float); float (*getP)(AEffect*, int32_t);
  int32_t numPrograms, numParams, numInputs, numOutputs, flags; intptr_t r1, r2; int32_t a, b, c; float io;
  void *obj, *user; int32_t uid, ver; void (*pr)(AEffect*, float**, float**, int32_t); void* pdr; char f[56];
};
static const int kCols = 12;                    // the SHAPE display's columns (ReverbIR::kCols)
static const int kPlay = 24;                    // the playhead's positions (ReverbEngine::kPlay)
enum { P_MIX, P_PREDELAY, P_LOWCUT, P_HIGHCUT, P_WIDTH, P_LENGTH, P_OUTPUT, P_IR, P_IR_PREV, P_IR_NEXT, P_IR_INFO,
       P_IR_PACK, P_IR_PACK_PREV, P_IR_PACK_NEXT, P_IR_SRC, P_IR_BROWSE, P_RESCAN, P_T3K_INFO, P_IR_DELETE,
       P_START, P_FADE_IN, P_FADE_OUT, P_STRETCH, P_REVERSE, P_FEEDBACK,
       P_WAVE0, P_PLAYHEAD = P_WAVE0 + kCols, P_SOURCE, P_PRESET, P_SONICS,
       P_MP_INFO, P_MP_SAVE, P_MP_DELETE, P_MP_PHONE, P_MENU, P_IR_LIST, P_MP_LIST, P_MENU_CLOSE, P_MENU_PREV, P_MENU_NEXT,
       P_MENU_TITLE, P_ROW1, P_ROW6 = P_ROW1 + 5, P_DECAY, P_LONG_IR, P_LONG_IR_TAP, P_LONG_IR_INFO, P_DUCK, P_PREDELAY_SYNC,
       P_PRESET_OPEN, P_MP_RENAME, P_KB, P_KB_TITLE, P_KB_NAME, P_KB_INFO, P_KB_KEY1, P_KB_CLEAR = P_KB_KEY1 + 40, P_KB_SPACE,
       P_KB_CANCEL, P_KB_OK, P_LENGTH_SYNC, P_FREEZE, P_DAMPING, P_DISTANCE, P_TAB, P_PG_SHAPE, P_PG_ROOM, P_PG_SCAN, P_TABS1, P_SCAN = P_TABS1 + 3, P_SCAN_POS, P_SCAN_TEX, P_SCAN_MIX,
       P_SCAN_MODE, P_SCAN_PITCH, P_GRAIN_SIZE, P_GRAIN_SPRAY, P_GRAIN_DENSITY, P_PG_SCAN_PAD, P_PG_SCAN_GRAINS, P_GRAIN_DIRECT,
       P_GRAIN_AIR, P_PITCH_SNAP, P_SW1, P_SPARK0 = P_SW1 + 4, P_PG_INFO = P_SPARK0 + 12, P_GRAIN_SYNC, P_BEND, P_SHIMMER, P_MOTION, P_AGE, P_TOTAL };
static const int kPresets = 19;                 // factory presets after Init (PRESET's options: Init + 19)
static int fails = 0;
#define CHECK(c, ...) do { printf("%s ", (c) ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!(c)) fails++; } while (0)
static AEffect* (*entry)(hostcb);
static std::atomic<int> n_update{0}, n_automate{0};   // the host calls a plugin makes (UpdateDisplay, Automate)
static std::atomic<bool> echo_automate{false};         // as MPC: an Automate is written back with setParameter at once
struct VstTimeInfo {
  double samplePos, sampleRate, nanoSeconds, ppqPos, tempo, barStartPos, cycleStartPos, cycleEndPos;
  int32_t timeSigNumerator, timeSigDenominator, smpteOffset, smpteFrameRate, samplesToNextClock, flags;
};
static std::atomic<double> host_tempo{0};              // the project tempo the host gives (0: none, as no tempo valid)
static intptr_t host(AEffect* e, int32_t op, int32_t idx, intptr_t, void*, float opt) {
  if (op == 42) n_update++;
  if (op == 0) { n_automate++; if (echo_automate && e) e->setP(e, idx, opt); }
  if (op == 7) {                                       // audioMasterGetTime
    static thread_local VstTimeInfo ti;
    ti = VstTimeInfo(); ti.sampleRate = 44100; ti.tempo = host_tempo; ti.flags = host_tempo > 0 ? (1 << 10) : 0;
    return (intptr_t)&ti;
  }
  return op == 1 ? 2400 : 0;
}
static void play_paced(AEffect* a, double secs) {   // audio at MPC's pace (the plugin reports to the host from process)
  std::vector<float> l(128, 0.f), r(128, 0.f), ol(128), orr(128);
  const auto t0 = std::chrono::steady_clock::now();
  for (long b = 0; b < (long)(secs * 44100 / 128); b++) {
    std::this_thread::sleep_until(t0 + std::chrono::microseconds((long long)(b * 128 * 1e6 / 44100)));
    float* in[2] = {l.data(), r.data()}; float* out[2] = {ol.data(), orr.data()};
    a->pr(a, in, out, 128);
  }
}
static std::string disp(AEffect* a, int i) { char b[256] = {0}; a->d(a, 7, i, 0, b, 0); return b; }
static bool wait_for(std::function<bool()> ok, double secs = 30) {
  for (int i = 0; i < secs * 50; i++) { if (ok()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
  return ok();
}
static bool idle(AEffect* a) { auto s = disp(a, P_IR_INFO); return s != "Searching..." && s != "Loading..."; }
static AEffect* open_plugin() {
  AEffect* a = entry(host);
  a->d(a, 0, 0, 0, nullptr, 0); a->d(a, 10, 0, 0, nullptr, 44100.f); a->d(a, 11, 0, 128, nullptr, 0); a->d(a, 12, 0, 1, nullptr, 0);
  return a;
}
static void press(AEffect* a, int i) { a->setP(a, i, 1.0f); }
// rms of the wet part: a burst then silence; returns the tail's rms (after the burst), checks finiteness
static double tail_rms(AEffect* a, bool* finite) {
  std::vector<float> l(128), r(128), ol(128), orr(128);
  double acc = 0; long n = 0; bool fin = true; static long ph = 0;
  for (int b = 0; b < 300; b++) {
    for (int i = 0; i < 128; i++, ph++) l[i] = r[i] = b < 40 ? (float)(0.3 * std::sin(2 * M_PI * 220 * ph / 44100.0)) : 0.0f;
    float* in[2] = {l.data(), r.data()}; float* out[2] = {ol.data(), orr.data()};
    a->pr(a, in, out, 128);
    for (int i = 0; i < 128; i++) { if (!std::isfinite(ol[i]) || !std::isfinite(orr[i])) fin = false; if (b >= 60) { acc += ol[i] * ol[i]; n++; } }
  }
  if (finite) *finite = fin;
  return std::sqrt(acc / std::max(1L, n));
}

// rms of the reverb between 5.5 and 6.5 s after a short burst: zero when the IR is cut at 5 s, not with LONG IR
static double late_rms(AEffect* a) {
  std::vector<float> l(128), r(128), ol(128), orr(128);
  double acc = 0; long n = 0;
  const long b0 = (long)(5.5 * 44100 / 128), b1 = (long)(6.5 * 44100 / 128);
  for (long b = 0; b < b1; b++) {
    for (int i = 0; i < 128; i++) l[i] = r[i] = (b < 4) ? (float)(0.3 * std::sin(2 * M_PI * 330 * (b * 128 + i) / 44100.0)) : 0.0f;
    float* in[2] = {l.data(), r.data()}; float* out[2] = {ol.data(), orr.data()};
    a->pr(a, in, out, 128);
    if (b >= b0) for (int i = 0; i < 128; i++) { acc += (double)ol[i] * ol[i]; n++; }
  }
  return std::sqrt(acc / std::max(1L, n));
}
static std::string chunk_of(AEffect* a) { void* c = nullptr; intptr_t len = a->d(a, 23, 0, 0, &c, 0); return std::string((const char*)c, len > 0 ? len - 1 : 0); }

int main(int argc, char** argv) {
  if (argc < 3) { printf("usage: plugin_test <plugin.so> <wavs dir>\n"); return 2; }
  const std::string W = argv[2], tag = std::to_string((long)getpid());
  fs::path m1 = fs::temp_directory_path() / ("irrev_card1_" + tag), m2 = fs::temp_directory_path() / ("irrev_card2_" + tag);
  std::error_code ec; fs::remove_all(m1, ec); fs::remove_all(m2, ec);
  fs::create_directories(m1 / "662522/reverbs/Halls"); fs::create_directories(m1 / "662522/NAM/Reverbs/Rooms");
  fs::copy_file(W + "/stereo_ext_float.wav", m1 / "662522/reverbs/Halls/Big Hall.wav");
  fs::copy_file(W + "/pcm24.wav", m1 / "662522/reverbs/Halls/Small Hall.wav");
  fs::copy_file(W + "/ext_pcm24.wav", m1 / "662522/NAM/Reverbs/Rooms/Studio Room.wav");
  std::ofstream(m1 / "662522/reverbs/zz broken.wav") << "not a wav";
  setenv("MPCNAM_MEDIA", m1.c_str(), 1);
  setenv("MPCNAM_T3K_DEST", m1.c_str(), 1);
  const fs::path pdir = m1 / "my-presets";
  setenv("MPCNAM_PRESETS", pdir.c_str(), 1);

  void* h = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!h) { printf("FAIL dlopen: %s\n", dlerror()); return 1; }
  entry = (AEffect * (*)(hostcb)) dlsym(h, "VSTPluginMain");
  AEffect* a = open_plugin();
  char name[64] = {0}, vendor[64] = {0}; a->d(a, 45, 0, 0, name, 0); a->d(a, 47, 0, 0, vendor, 0);
  CHECK(a->magic == 0x56737450 && a->numParams == P_TOTAL && a->numInputs == 2 && a->numOutputs == 2,
        "VST2 effect \"%s\" by \"%s\", %d parameters, stereo", name, vendor, (int)P_TOTAL);
  bool names = true; for (int i = 0; i < a->numParams; i++) { char n[64] = {0}; a->d(a, 8, i, 0, n, 0); if (!n[0]) names = false; }
  CHECK(names, "every parameter has a name");
  CHECK(disp(a, P_MIX) == "30%" && disp(a, P_HIGHCUT) == "12.0 kHz" && disp(a, P_LOWCUT) == "80 Hz" && disp(a, P_OUTPUT) == "0.0 dB",
        "values read naturally: [%s] [%s] [%s] [%s]", disp(a, P_MIX).c_str(), disp(a, P_LOWCUT).c_str(), disp(a, P_HIGHCUT).c_str(), disp(a, P_OUTPUT).c_str());
  { // Low Cut and High Cut turn on a log scale: the middle is 141 Hz / 4.5 kHz
    const float lc = a->getP(a, P_LOWCUT), hc = a->getP(a, P_HIGHCUT);
    CHECK(std::fabs(lc - 0.3544f) < 0.002f && std::fabs(hc - 0.8295f) < 0.002f, "defaults on the log scale: %.4f %.4f", lc, hc);
    a->setP(a, P_LOWCUT, 0.5f); a->setP(a, P_HIGHCUT, 0.5f);
    CHECK(disp(a, P_LOWCUT) == "141 Hz" && disp(a, P_HIGHCUT) == "4.5 kHz", "log knobs at the middle: [%s] [%s]", disp(a, P_LOWCUT).c_str(), disp(a, P_HIGHCUT).c_str());
    a->setP(a, P_LOWCUT, lc); a->setP(a, P_HIGHCUT, hc);
    CHECK(disp(a, P_LOWCUT) == "80 Hz" && disp(a, P_HIGHCUT) == "12.0 kHz", "and back: [%s] [%s]", disp(a, P_LOWCUT).c_str(), disp(a, P_HIGHCUT).c_str());
  }

  CHECK(wait_for([&] { return idle(a); }), "the drives are searched");
  { bool f0 = false; double dry_tail = tail_rms(a, &f0);
    CHECK(disp(a, P_IR) == "No IR" && disp(a, P_IR_INFO).find("Init") == 0 && disp(a, P_PRESET) == "Init" &&
          disp(a, P_SOURCE) == "Factory" && f0 && dry_tail < 1e-9,
          "a fresh plugin is Init: [%s] [%s], preset %s, source %s, the dry signal only (tail %.1e)", disp(a, P_IR).c_str(),
          disp(a, P_IR_INFO).c_str(), disp(a, P_PRESET).c_str(), disp(a, P_SOURCE).c_str(), dry_tail); }
  a->setP(a, P_SOURCE, 1.0f);                     // My IRs: the reverbs/ folders
  press(a, P_IR_NEXT);
  CHECK(wait_for([&] { return idle(a) && disp(a, P_IR) != "No IR"; }), "My IRs: NEXT picks the first IR");
  CHECK(disp(a, P_IR) == "Big Hall" && disp(a, P_IR_PACK) == "Halls" && disp(a, P_IR_INFO) == "IR 1 of 2 \xC2\xB7 Local \xC2\xB7 Stereo",
        "first IR: [%s] in [%s]: [%s]", disp(a, P_IR).c_str(), disp(a, P_IR_PACK).c_str(), disp(a, P_IR_INFO).c_str());
  { const std::string so = disp(a, P_SONICS);
    CHECK(so.rfind("decay ", 0) == 0 && (so.find(" s \xC2\xB7 ") != std::string::npos || so.find(" s+ \xC2\xB7 ") != std::string::npos) &&
          so.find("wide") != std::string::npos,
          "the room, in words: [%s]", so.c_str()); }
  bool fin;
  double wet = tail_rms(a, &fin);
  CHECK(fin && wet > 1e-4, "it reverberates: the tail after a burst has rms %.4f", wet);
  a->setP(a, P_MIX, 0.0f); double dry = tail_rms(a, nullptr); a->setP(a, P_MIX, 0.3f);
  CHECK(dry < 1e-6, "Mix 0: no tail (rms %.1e)", dry);
  press(a, P_IR_NEXT); wait_for([&] { return idle(a); });
  CHECK(disp(a, P_IR) == "Small Hall" && disp(a, P_IR_INFO) == "IR 2 of 2 \xC2\xB7 Local \xC2\xB7 Mono", "next: [%s] [%s]", disp(a, P_IR).c_str(), disp(a, P_IR_INFO).c_str());
  press(a, P_IR_PACK_NEXT); wait_for([&] { return idle(a); });
  CHECK(disp(a, P_IR) == "Studio Room" && disp(a, P_IR_PACK) == "Rooms", "NEXT PACK: [%s] in [%s] (EXTENSIBLE, no fact chunk)", disp(a, P_IR).c_str(), disp(a, P_IR_PACK).c_str());
  press(a, P_IR_PACK_NEXT); wait_for([&] { return idle(a); });
  CHECK(disp(a, P_IR) == "zz broken" && disp(a, P_IR_PACK) == "Loose files" && disp(a, P_IR_INFO) == "Not a WAV file",
        "a broken file says why: [%s] [%s]", disp(a, P_IR).c_str(), disp(a, P_IR_INFO).c_str());
  tail_rms(a, &fin);
  CHECK(fin, "audio keeps running");
  press(a, P_IR_PACK_NEXT); wait_for([&] { return idle(a); });
  CHECK(disp(a, P_IR) == "Big Hall", "NEXT PACK wraps around: [%s]", disp(a, P_IR).c_str());
  press(a, P_IR_PACK_PREV); wait_for([&] { return idle(a); });
  CHECK(disp(a, P_IR) == "zz broken", "PREV PACK wraps around: [%s]", disp(a, P_IR).c_str());
  press(a, P_IR_PACK_NEXT); wait_for([&] { return idle(a); });
  a->setP(a, P_LENGTH, 0.0f);                    // 5%: the IR is prepared again, shorter
  wait_for([&] { return idle(a); });
  double shortwet = tail_rms(a, nullptr);
  a->setP(a, P_LENGTH, 1.0f); wait_for([&] { return idle(a); });
  CHECK(disp(a, P_LENGTH) == "100%" && shortwet < wet, "Length 5%%: a shorter tail (rms %.4f vs %.4f)", shortwet, wet);

  { // IR shaping: Reverse prepares the IR again (in the background) and changes the sound
    double before = tail_rms(a, nullptr);
    a->setP(a, P_REVERSE, 1.0f);
    wait_for([&] { return idle(a); });
    bool rfin = false;
    double after = tail_rms(a, &rfin);
    CHECK(disp(a, P_REVERSE) == "On" && rfin && std::fabs(after - before) > 1e-6,
          "REVERSE on: the IR is prepared again; tail rms %.5f -> %.5f", before, after);
    a->setP(a, P_REVERSE, 0.0f); wait_for([&] { return idle(a); });
    CHECK(disp(a, P_STRETCH) == "100%" && disp(a, P_FADE_OUT) == "10%" && disp(a, P_FEEDBACK) == "0%",
          "shaping defaults: stretch %s, fade out %s, feedback %s", disp(a, P_STRETCH).c_str(), disp(a, P_FADE_OUT).c_str(), disp(a, P_FEEDBACK).c_str());
  }

  { // the waveform (kCols read-only columns: level x tone) and the playhead: a note starts it, it crosses the IR, then hides
    int nonzero = 0, first = (int)lroundf(a->getP(a, P_WAVE0) * 23) % 8, last = (int)lroundf(a->getP(a, P_WAVE0 + kCols - 1) * 23) % 8;
    for (int c = 0; c < kCols; c++) if (a->getP(a, P_WAVE0 + c) > 0) nonzero++;
    CHECK(nonzero >= 9 && first >= last && a->d(a, 26, P_WAVE0, 0, nullptr, 0) == 0,
          "the waveform: %d of 12 columns lit, %d at the start, %d at the end (decaying); not automatable", nonzero, first, last);
    a->setP(a, P_WAVE0, 1.0f);
    CHECK((int)lroundf(a->getP(a, P_WAVE0) * 23) % 8 == first, "the waveform is read-only (a host write is ignored)");
    std::vector<float> l(128, 0.0f), r(128, 0.0f), ol(128), orr(128);
    float* in[2] = {l.data(), r.data()}; float* out[2] = {ol.data(), orr.data()};
    for (int b = 0; b < 600; b++) a->pr(a, in, out, 128);                 // silence: no playhead
    const int idle_col = (int)lroundf(a->getP(a, P_PLAYHEAD) * kPlay);
    l[0] = r[0] = 0.8f; a->pr(a, in, out, 128); l[0] = r[0] = 0.0f;       // a note
    const int at_note = (int)lroundf(a->getP(a, P_PLAYHEAD) * kPlay);
    int max_col = at_note; bool moved = false;
    for (int b = 0; b < 2000; b++) { a->pr(a, in, out, 128); int c = (int)lroundf(a->getP(a, P_PLAYHEAD) * kPlay); if (c > at_note) moved = true; max_col = std::max(max_col, c); }
    const int after = (int)lroundf(a->getP(a, P_PLAYHEAD) * kPlay);
    CHECK(idle_col == 0 && at_note == 1 && moved && max_col == kPlay && after == 0,
          "the playhead: hidden (%d), a note starts it at 1 (%d), it crosses to %d, then hides (%d)", idle_col, at_note, max_col, after);
    // a MIDI note-on (when the host sends MIDI to the effect) starts it too, with no sound at all
    char can[] = "receiveVstMidiEvent";
    struct { int32_t type, byteSize, deltaFrames, flags, noteLength, noteOffset; unsigned char midi[4]; char pad[4]; } on = {1, 32, 0, 0, 0, 0, {0x90, 60, 100, 0}, {0}};
    struct { int32_t n; intptr_t res; void* ev[2]; } evs = {1, 0, {&on, nullptr}};
    const intptr_t can_midi = a->d(a, 51, 0, 0, can, 0);
    a->d(a, 25, 0, 0, &evs, 0); a->pr(a, in, out, 128);
    const int at_midi = (int)lroundf(a->getP(a, P_PLAYHEAD) * kPlay);
    on.midi[2] = 0; for (int b = 0; b < 2000; b++) a->pr(a, in, out, 128);   // (a note-on of velocity 0 is a note-off)
    a->d(a, 25, 0, 0, &evs, 0); a->pr(a, in, out, 128);
    const int at_off = (int)lroundf(a->getP(a, P_PLAYHEAD) * kPlay);
    CHECK(can_midi == 1 && at_midi == 1 && at_off == 0, "MIDI: the plugin takes MIDI (%ld), a note-on starts the playhead (%d), a note-off doesn't (%d)",
          (long)can_midi, at_midi, at_off);
  }

  { // presets: the PRESET list (a popup on the page) loads a factory IR with its settings; Init clears it
    AEffect* pz = open_plugin();
    wait_for([&] { return idle(pz); });
    pz->setP(pz, P_PRESET_OPEN, 1.0f);                         // the list opens
    pz->setP(pz, P_PRESET, 3.0f / kPresets);                   // "Fluorescent Hall"
    wait_for([&] { return idle(pz) && disp(pz, P_IR) == "Fluorescent Hall"; }, 60);
    bool pf = false; double pt = tail_rms(pz, &pf);
    CHECK(pz->getP(pz, P_PRESET_OPEN) == 0 && disp(pz, P_PRESET) == "Fluorescent Hall" && disp(pz, P_SOURCE) == "Factory" &&
          disp(pz, P_IR) == "Fluorescent Hall" && disp(pz, P_IR_PACK) == "Spaces \xC2\xB7 best on keys, pads" && disp(pz, P_MIX) == "40%" &&
          disp(pz, P_PREDELAY) == "30 ms" && pf && pt > 1e-4,
          "a preset: the list closes, [%s] in [%s] [%s], mix %s, pre-delay %s, it reverberates (%.4f)", disp(pz, P_IR).c_str(),
          disp(pz, P_IR_PACK).c_str(), disp(pz, P_IR_INFO).c_str(), disp(pz, P_MIX).c_str(), disp(pz, P_PREDELAY).c_str(), pt);
    press(pz, P_IR_DELETE);
    CHECK(disp(pz, P_IR_INFO) == "Factory IRs can't be deleted" && fs::exists(std::string(getenv("MPCNAM_FACTORY")) + "/Spaces/Fluorescent_Hall.wav"),
          "DELETE refuses a factory IR: [%s]", disp(pz, P_IR_INFO).c_str());
    void* pc = nullptr; intptr_t pl = pz->d(pz, 23, 0, 0, &pc, 0); std::string ps((const char*)pc, pl);
    AEffect* pr = open_plugin();
    pr->d(pr, 24, 0, pl, (void*)ps.c_str(), 0);
    wait_for([&] { return idle(pr) && disp(pr, P_IR) == "Fluorescent Hall"; }, 60);
    CHECK(disp(pr, P_IR) == "Fluorescent Hall" && disp(pr, P_SOURCE) == "Factory" && pr->getP(pr, P_PRESET_OPEN) == 0,
          "a project on a factory IR reopens with it: [%s] (%s)", disp(pr, P_IR).c_str(), disp(pr, P_SOURCE).c_str());
    pr->d(pr, 1, 0, 0, nullptr, 0);
    { // a pick costs the host little: setParameter returns at once (never waits on the worker), and MPC is asked to
      // redraw its screen once (an UpdateDisplay rebuilds the whole page), not once for the pick and again for the IR
      play_paced(pz, 0.5);
      n_update = 0; n_automate = 0;
      const auto t0 = std::chrono::steady_clock::now();
      pz->setP(pz, P_PRESET, 6.0f / kPresets);                 // "Tape Corridor"
      const double set_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      std::atomic<double> ready_ms{-1};                        // when the IR was ready (the UI thread's view)
      std::thread ui([&] { while (ready_ms < 0) { if (idle(pz) && disp(pz, P_IR) == "Tape Corridor")
          ready_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        else if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(5)) break; std::this_thread::sleep_for(std::chrono::milliseconds(2)); } });
      play_paced(pz, 1.0);
      ui.join();
      // one redraw when the IR is ready within the hold (600 ms; a factory IR: ~30 ms on a PC, ~400 under qemu-arm)
      const int want = ready_ms >= 0 && ready_ms < 500 ? 1 : 2;
      CHECK(set_ms < 5 && n_update >= 1 && n_update <= want && n_automate <= 40 && disp(pz, P_IR) == "Tape Corridor",
            "a preset pick: setParameter %.2f ms, %d UpdateDisplay (IR ready in %.0f ms), %d Automate, [%s]", set_ms, n_update.load(),
            ready_ms.load(), n_automate.load(), disp(pz, P_IR).c_str());
      n_update = 0;
      for (int k = 0; k < 20; k++) { pz->setP(pz, P_MIX, 0.3f + 0.01f * k); play_paced(pz, 0.02); }   // a knob turned for 0.4 s
      play_paced(pz, 0.3);
      CHECK(n_update >= 2 && n_update <= 6 && disp(pz, P_MIX) == "49%", "a knob turned for 0.4 s: %d UpdateDisplays (paced, at most one per 100 ms), mix %s",
            n_update.load(), disp(pz, P_MIX).c_str());
    }
    {   // the fourth column: Textures (not rooms), each with its IR
      const char* tex[] = {"Struck Pipe", "Grain Cloud", "Tuned Chord", "Breath", "Bouncing Ball"};
      int found = 0;
      for (int k = 0; k < 5; k++) {
        pz->setP(pz, P_PRESET, (15.0f + k) / kPresets);
        if (wait_for([&] { return idle(pz) && disp(pz, P_IR) == tex[k]; }, 20) && disp(pz, P_PRESET) == tex[k] && disp(pz, P_IR_PACK).rfind("Textures \xC2\xB7 best on ", 0) == 0) found++;
      }
      bool tf = false; const double tt = tail_rms(pz, &tf);
      CHECK(found == 5 && tf && tt > 1e-5, "the Textures presets: %d of 5 load their IR, [%s] sounds (%.4f)", found, disp(pz, P_IR).c_str(), tt);
    }
    {   // MPC's own PRESET menu: VST programs by use (Init, Drum/Vocal/Keys/Pad/FX "Use: Name"), then My IRs
      auto pname = [&](int k) { char b[64] = {0}; pz->d(pz, 29, k, 0, b, 0); return std::string(b); };
      bool short_ok = true;
      for (int k = 0; k < pz->numPrograms; k++) short_ok = short_ok && !pname(k).empty() && pname(k).size() <= 23;
      int big = -1;
      for (int k = kPresets + 1; k < pz->numPrograms; k++) if (pname(k) == "My IR: Big Hall") big = k;
      CHECK(pz->numPrograms > kPresets + 1 && short_ok && pname(0) == "Init" && pname(1) == "Drum: Empty Mall" &&
            pname(3) == "Drum: Stairwell Flutter" && pname(12) == "Keys: Liminal Hz" && pname(19) == "FX: Breath" &&
            pname(kPresets + 1).rfind("My IR: ", 0) == 0 && big > kPresets,
            "%d programs, all <= 23 characters: [%s] [%s] [%s] [%s] [%s], My IRs from [%s]", pz->numPrograms, pname(0).c_str(),
            pname(1).c_str(), pname(3).c_str(), pname(12).c_str(), pname(19).c_str(), pname(kPresets + 1).c_str());
      pz->d(pz, 2, 0, 12, nullptr, 0);                         // effSetProgram: Liminal Hz
      wait_for([&] { return idle(pz) && disp(pz, P_IR) == "Liminal Hz"; }, 20);
      char cur[64] = {0}; pz->d(pz, 5, 0, 0, cur, 0);
      const bool picked = disp(pz, P_PRESET) == "Liminal Hz" && pz->d(pz, 3, 0, 0, nullptr, 0) == 12 && std::string(cur) == "Keys: Liminal Hz" &&
                          disp(pz, P_IR_PACK) == "Strange \xC2\xB7 best on chords, pads";
      pz->setP(pz, P_MIX, 0.77f);                              // an edit, then the host re-selects the same program
      pz->d(pz, 2, 0, 12, nullptr, 0);
      CHECK(picked && disp(pz, P_MIX) == "77%", "effSetProgram 12 loads [%s] ([%s], pack [%s]); re-selecting it keeps edits (mix %s)",
            disp(pz, P_PRESET).c_str(), cur, disp(pz, P_IR_PACK).c_str(), disp(pz, P_MIX).c_str());
      pz->d(pz, 2, 0, big, nullptr, 0);                        // a My IR from the menu: Init's settings with that IR
      wait_for([&] { return idle(pz) && disp(pz, P_IR) == "Big Hall"; }, 20);
      char cur2[64] = {0}; pz->d(pz, 5, 0, 0, cur2, 0);
      CHECK(disp(pz, P_IR) == "Big Hall" && disp(pz, P_SOURCE) == "My IRs" && disp(pz, P_MIX) == "30%" && disp(pz, P_PRESET) == "Init" &&
            std::string(cur2) == "My IR: Big Hall", "a My IR program: [%s] in %s, Init's settings (mix %s), menu [%s]",
            disp(pz, P_IR).c_str(), disp(pz, P_SOURCE).c_str(), disp(pz, P_MIX).c_str(), cur2);
      // the page: any My IR picked (after a factory preset, after an edit, from another My IR) goes back to Init;
      // the same IR picked again keeps your edits
      pz->setP(pz, P_PRESET, 3.0f / kPresets);                 // Fluorescent Hall: mix 40%
      wait_for([&] { return idle(pz) && disp(pz, P_IR) == "Fluorescent Hall"; }, 20);
      pz->setP(pz, P_MIX, 0.5f);                               // an edit
      pz->setP(pz, P_SOURCE, 1.0f);                            // My IRs
      press(pz, P_IR_NEXT);
      wait_for([&] { return idle(pz); }, 20);
      const std::string m1v = disp(pz, P_MIX), p1v = disp(pz, P_PRESET), ir1 = disp(pz, P_IR);
      pz->setP(pz, P_MIX, 0.6f);                               // an edit on that My IR, then the next My IR
      press(pz, P_IR_NEXT);
      wait_for([&] { return idle(pz); }, 20);
      const std::string m2v = disp(pz, P_MIX), ir2 = disp(pz, P_IR);
      pz->setP(pz, P_MIX, 0.5f);                               // an edit, then the same IR again (the host re-sending it)
      pz->setP(pz, P_IR, pz->getP(pz, P_IR));
      wait_for([&] { return idle(pz); }, 20);
      CHECK(m1v == "30%" && p1v == "Init" && m2v == "30%" && ir1 != ir2 && disp(pz, P_MIX) == "50%",
            "a My IR after an edited factory preset: Init (mix %s, %s); the next My IR [%s -> %s]: Init again (mix %s); "
            "the same IR again keeps the edit (mix %s)", m1v.c_str(), p1v.c_str(), ir1.c_str(), ir2.c_str(), m2v.c_str(),
            disp(pz, P_MIX).c_str());
      // a project's state, then the host re-selecting a program at once: the project's sound stays
      const std::string ch = chunk_of(pz);
      pz->d(pz, 24, 0, (intptr_t)ch.size() + 1, (void*)ch.c_str(), 0);
      pz->d(pz, 2, 0, 1, nullptr, 0);                          // (Empty Mall)
      press(pz, P_IR_NEXT);                                    // (the host restoring the IR: no Init)
      wait_for([&] { return idle(pz); }, 20);
      CHECK(disp(pz, P_MIX) == "50%" && disp(pz, P_PRESET) != "Empty Mall", "a program or IR set just after a project's state "
            "keeps its sound (mix %s, %s)", disp(pz, P_MIX).c_str(), disp(pz, P_PRESET).c_str());
      pz->setP(pz, P_SOURCE, 0.0f);
      wait_for([&] { return idle(pz); }, 20);
    }
    pz->setP(pz, P_PRESET, 0.0f);                              // Init
    wait_for([&] { return idle(pz); });
    bool zf = false; double zt = tail_rms(pz, &zf);
    CHECK(disp(pz, P_IR) == "No IR" && disp(pz, P_MIX) == "30%" && disp(pz, P_PRESET) == "Init" && zf && zt < 1e-9,
          "Init: no IR, default settings, the dry signal only ([%s], mix %s, tail %.1e)", disp(pz, P_IR).c_str(), disp(pz, P_MIX).c_str(), zt);
    pz->d(pz, 1, 0, 0, nullptr, 0);
  }


  { // The list laid over the page: My Presets (SAVE, tap a row, DELETE, pages, projects, files renamed on a computer, a
    // missing IR, the phone page) and the IR List
    fs::remove_all(pdir, ec);
    AEffect* mp = open_plugin();
    auto info = [&] { return disp(mp, P_MP_INFO); };
    auto row = [&](AEffect* x, int r) { return disp(x, P_ROW1 + r); };
    auto on = [&](AEffect* x, int r) { return x->getP(x, P_ROW1 + r) > 0.5f; };
    auto menu = [&](AEffect* x) { return (int)lroundf(x->getP(x, P_MENU) * 2); };
    auto title = [&](AEffect* x) { return disp(x, P_MENU_TITLE); };
    auto tap = [&](AEffect* x, int r) { x->setP(x, P_ROW1 + r, 1.0f); };
    auto kb_on = [&] { return mp->getP(mp, P_KB) > 0.5f; };
    auto kb_save = [&] {                       // SAVE opens the keyboard with a name from the IR; its SAVE keeps it
      press(mp, P_MP_SAVE);
      CHECK(kb_on() && disp(mp, P_KB_TITLE) == "Name the new preset", "SAVE opens the keyboard: [%s] [%s]", disp(mp, P_KB_TITLE).c_str(), disp(mp, P_KB_NAME).c_str());
      press(mp, P_KB_OK);
      wait_for([&] { return !kb_on(); }, 10);
    };
    wait_for([&] { return info() != "Searching..."; }, 20);
    CHECK(menu(mp) == 0 && title(mp) == "" && row(mp, 0) == "" && disp(mp, P_PRESET) == "Init", "the list starts closed and empty: [%s]", title(mp).c_str());
    tap(mp, 0); mp->setP(mp, P_MENU, 1.0f); mp->setP(mp, P_MENU_NEXT, 1.0f);
    CHECK(menu(mp) == 0, "a row tap or a write to the menu state does nothing while it is closed");
    press(mp, P_MP_LIST);
    CHECK(menu(mp) == 2 && title(mp) == "No saved presets" && row(mp, 0) == "" && !on(mp, 0) && info() == "Tap SAVE to keep the current sound",
          "My Presets opens, nothing saved yet: [%s] [%s]", title(mp).c_str(), info().c_str());
    press(mp, P_MP_DELETE);
    CHECK(info() == "Pick a saved preset first", "DELETE with nothing selected says so: [%s]", info().c_str());
    mp->setP(mp, P_PRESET, 3.0f / kPresets);                                  // Fluorescent Hall: mix 40%, pre-delay 30 ms
    wait_for([&] { return idle(mp) && disp(mp, P_IR) == "Fluorescent Hall"; }, 60);
    mp->setP(mp, P_MIX, 0.7f);
    kb_save();
    wait_for([&] { return row(mp, 0) == "Fluorescent Hall"; }, 10);
    CHECK(row(mp, 0) == "Fluorescent Hall" && on(mp, 0) && info() == "Saved: Fluorescent Hall" && title(mp) == "Presets 1-1 of 1" &&
          disp(mp, P_PRESET) == "My: Fluorescent Hall" && fs::exists(pdir / "Fluorescent Hall.lhzp"),
          "SAVE: named from the IR, listed, the one in use, shown as the preset: [%s] [%s] [%s] [%s]", row(mp, 0).c_str(), info().c_str(), title(mp).c_str(), disp(mp, P_PRESET).c_str());
    kb_save();
    wait_for([&] { return row(mp, 1) == "Fluorescent Hall 2"; }, 10);
    CHECK(row(mp, 1) == "Fluorescent Hall 2" && on(mp, 1) && !on(mp, 0) && fs::exists(pdir / "Fluorescent Hall 2.lhzp") && title(mp) == "Presets 1-2 of 2",
          "a second SAVE gets a free name: [%s] [%s]", row(mp, 1).c_str(), title(mp).c_str());
    mp->setP(mp, P_PRESET, 0.0f);                                              // Init: no IR, defaults
    wait_for([&] { return idle(mp) && disp(mp, P_IR) == "No IR"; }, 20);
    CHECK(disp(mp, P_MIX) == "30%" && disp(mp, P_PRESET) == "Init" && !on(mp, 0) && !on(mp, 1) && info() == "Tap a preset to load it",
          "Init in between: mix %s, [%s], no row in use", disp(mp, P_MIX).c_str(), disp(mp, P_PRESET).c_str());
    tap(mp, 0);
    wait_for([&] { return idle(mp) && disp(mp, P_IR) == "Fluorescent Hall" && disp(mp, P_MIX) == "70%"; }, 60);
    { bool lf = false; double lt = tail_rms(mp, &lf);
      CHECK(on(mp, 0) && !on(mp, 1) && disp(mp, P_MIX) == "70%" && disp(mp, P_PREDELAY) == "30 ms" && disp(mp, P_IR) == "Fluorescent Hall" &&
            disp(mp, P_SOURCE) == "Factory" && info() == "IR: Fluorescent Hall" && menu(mp) == 2 && lf && lt > 1e-4,
            "a row tap loads it (settings and IR, it reverberates), the list stays open: mix %s [%s] (%.4f)", disp(mp, P_MIX).c_str(), info().c_str(), lt); }
    // the IR List: the My IRs files, a row tap selects like the arrows do
    mp->setP(mp, P_SOURCE, 1.0f);
    press(mp, P_IR_LIST);
    const std::string t0 = title(mp);
    CHECK(menu(mp) == 1 && t0.find("IRs 1-") == 0 && row(mp, 0).find("Big Hall") != std::string::npos && !on(mp, 0),
          "the IR List opens on the My IRs list: [%s] [%s]", t0.c_str(), row(mp, 0).c_str());
    tap(mp, 0);
    wait_for([&] { return idle(mp) && disp(mp, P_IR) == "Big Hall"; }, 20);
    CHECK(disp(mp, P_IR) == "Big Hall" && on(mp, 0) && menu(mp) == 1, "a row tap selects the IR: [%s]", disp(mp, P_IR).c_str());
    {   // a very long name scrolls, then stops at its end (and starts over when the page appears again)
      const std::string longn = "Zzz Very Long Impulse Response Name From A Big Open Industrial Space Capture Final Take v2";
      const fs::path lf = m1 / "662522/reverbs/Halls" / (longn + ".wav");
      fs::copy_file(W + "/pcm24.wav", lf);
      press(mp, P_RESCAN);
      auto find_row = [&]() { for (int r = 0; r < 6; r++) if (row(mp, r).find("Very Long") != std::string::npos || row(mp, r).find("Final Take") != std::string::npos) return r; return -1; };
      wait_for([&] { return idle(mp) && menu(mp) == 1 && find_row() >= 0; }, 30);
      press(mp, P_MENU_CLOSE); press(mp, P_IR_LIST);
      const int rr = find_row();
      CHECK(rr >= 0 && row(mp, rr).find("Halls") != std::string::npos && row(mp, rr).find("Zzz Very") != std::string::npos,
            "a long name starts whole: [%s]", rr >= 0 ? row(mp, rr).c_str() : "?");
      std::string prev;
      wait_for([&] { if (rr < 0) return true; const std::string c = row(mp, rr); const bool ok = c == prev && c.find("Zzz Very") == std::string::npos; prev = c;
                     if (!ok) std::this_thread::sleep_for(std::chrono::milliseconds(400)); return ok; }, 20);   // slid, and not moving any more
      const std::string end1 = rr >= 0 ? row(mp, rr) : "";
      std::this_thread::sleep_for(std::chrono::milliseconds(900));
      const std::string end2 = rr >= 0 ? row(mp, rr) : "";
      CHECK(rr >= 0 && end1 == end2 && end1.size() >= 8 && end1.size() < longn.size() + 10 && end1.compare(end1.size() - 2, 2, "v2") == 0,
            "it slides to the end and stops there: [%s] [%s]", end1.c_str(), end2.c_str());
      CHECK(row(mp, 0).find("Big Hall") != std::string::npos, "a short name never moves: [%s]", row(mp, 0).c_str());
      press(mp, P_MENU_CLOSE); press(mp, P_IR_LIST);
      CHECK(rr >= 0 && row(mp, rr).find("Zzz Very") != std::string::npos, "reopened, it starts over: [%s]", rr >= 0 ? row(mp, rr).c_str() : "?");
      fs::remove(lf);
      press(mp, P_RESCAN);
      wait_for([&] { return idle(mp) && find_row() < 0; }, 30);
    }
    mp->setP(mp, P_SOURCE, 0.0f);                                              // the factory list: all its IRs, paged
    { const int nf = atoi(title(mp).substr(title(mp).rfind(' ') + 1).c_str());
      CHECK(nf >= 14 && title(mp).find("IRs 1-6 of ") == 0 && row(mp, 0).find("\xC2\xB7") != std::string::npos && row(mp, 5) != "",
            "Factory: six rows to a page, 'pack \xC2\xB7 name': [%s] [%s] [%s]", title(mp).c_str(), row(mp, 0).c_str(), row(mp, 5).c_str());
      press(mp, P_MENU_NEXT);
      CHECK(title(mp).find("IRs 7-12 of ") == 0, "NEXT: the next page: [%s]", title(mp).c_str());
      press(mp, P_MENU_PREV); press(mp, P_MENU_PREV);
      const int pages = (nf + 5) / 6, lastn = nf - (pages - 1) * 6;
      char want[64]; snprintf(want, sizeof want, "IRs %d-%d of %d", (pages - 1) * 6 + 1, nf, nf);
      CHECK(title(mp) == want && row(mp, lastn - 1) != "" && (lastn == 6 || row(mp, lastn) == ""), "PREV wraps to the last page: [%s] (want %s)", title(mp).c_str(), want);
      press(mp, P_MENU_NEXT);
      CHECK(title(mp).find("IRs 1-6 of ") == 0, "NEXT wraps to the first: [%s]", title(mp).c_str()); }
    mp->setP(mp, P_SOURCE, 1.0f);
    wait_for([&] { return disp(mp, P_IR) == "Big Hall" && on(mp, 0); }, 10);
    mp->setP(mp, P_MIX, 0.2f);
    press(mp, P_MENU_CLOSE);
    CHECK(menu(mp) == 0 && title(mp) == "" && row(mp, 0) == "", "CLOSE");
    press(mp, P_MP_LIST);
    kb_save();
    wait_for([&] { return row(mp, 0) == "Big Hall" && on(mp, 0); }, 10);
    CHECK(row(mp, 0) == "Big Hall" && row(mp, 1) == "Fluorescent Hall" && row(mp, 2) == "Fluorescent Hall 2" && on(mp, 0) && fs::exists(pdir / "Big Hall.lhzp"),
          "a preset on a My IRs file, listed by name: [%s] [%s] [%s]", row(mp, 0).c_str(), row(mp, 1).c_str(), row(mp, 2).c_str());
    mp->setP(mp, P_PRESET, 0.0f);
    wait_for([&] { return idle(mp) && disp(mp, P_IR) == "No IR"; }, 20);
    tap(mp, 1);
    wait_for([&] { return idle(mp) && disp(mp, P_IR) == "Fluorescent Hall"; }, 60);
    tap(mp, 0);
    wait_for([&] { return idle(mp) && disp(mp, P_IR) == "Big Hall" && disp(mp, P_MIX) == "20%"; }, 60);
    CHECK(disp(mp, P_SOURCE) == "My IRs" && disp(mp, P_MIX) == "20%" && on(mp, 0) && !on(mp, 1),
          "a row finds its IR in My IRs: [%s] (%s), mix %s", disp(mp, P_IR).c_str(), disp(mp, P_SOURCE).c_str(), disp(mp, P_MIX).c_str());
    tap(mp, 3);                                                                // past the end of the list
    CHECK(disp(mp, P_IR) == "Big Hall" && on(mp, 0), "an empty row does nothing");
    // pages of presets (4 to a page)
    for (int k = 1; k <= 3; k++) { std::ofstream f(pdir / ("Zeta " + std::to_string(k) + ".lhzp")); f << "liminal-hz-preset=1\nmix=" << 10 + k << "\n"; }
    press(mp, P_RESCAN);
    wait_for([&] { return title(mp) == "Presets 1-4 of 6"; }, 15);
    CHECK(title(mp) == "Presets 1-4 of 6" && row(mp, 3) == "Zeta 1", "six presets: four on a page: [%s] [%s]", title(mp).c_str(), row(mp, 3).c_str());
    press(mp, P_MENU_NEXT);
    CHECK(title(mp) == "Presets 5-6 of 6" && row(mp, 0) == "Zeta 2" && row(mp, 1) == "Zeta 3" && row(mp, 2) == "" && !on(mp, 0), "NEXT: [%s] [%s]", title(mp).c_str(), row(mp, 0).c_str());
    tap(mp, 1);
    wait_for([&] { return disp(mp, P_MIX) == "13%"; }, 10);
    CHECK(disp(mp, P_MIX) == "13%" && on(mp, 1) && disp(mp, P_PRESET) == "My: Zeta 3", "a row on page 2 loads it: mix %s [%s]", disp(mp, P_MIX).c_str(), disp(mp, P_PRESET).c_str());
    press(mp, P_MENU_NEXT);
    CHECK(title(mp) == "Presets 1-4 of 6", "NEXT wraps: [%s]", title(mp).c_str());
    // DELETE: two taps, permanently; the list closes up
    press(mp, P_MENU_NEXT);                                                    // page 2 holds Zeta 3 (selected)
    press(mp, P_MP_DELETE); press(mp, P_MP_DELETE);          // (one touch MPC delivers twice: it only asks)
    CHECK(info() == "Tap DELETE again to delete it permanently" && fs::exists(pdir / "Zeta 3.lhzp"), "one tap (even doubled) asks: [%s]", info().c_str());
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    press(mp, P_MP_DELETE);
    wait_for([&] { return !fs::exists(pdir / "Zeta 3.lhzp") && title(mp) == "Presets 5-5 of 5"; }, 10);
    CHECK(!fs::exists(pdir / "Zeta 3.lhzp") && fs::exists(pdir / "Zeta 2.lhzp") && title(mp) == "Presets 5-5 of 5" && row(mp, 1) == "" && disp(mp, P_PRESET) != "My: Zeta 3",
          "two taps delete it, nothing else: [%s] [%s] [%s]", info().c_str(), title(mp).c_str(), disp(mp, P_PRESET).c_str());
    fs::remove(pdir / "Zeta 1.lhzp"); fs::remove(pdir / "Zeta 2.lhzp");      // removed on a computer
    press(mp, P_RESCAN);
    wait_for([&] { return title(mp) == "Presets 1-3 of 3"; }, 15);
    CHECK(title(mp) == "Presets 1-3 of 3", "files removed on a computer: gone after RESCAN: [%s]", title(mp).c_str());
    tap(mp, 0);                                                                // Big Hall (what the project below holds)
    wait_for([&] { return idle(mp) && disp(mp, P_IR) == "Big Hall"; }, 60);
    // a project keeps the selection (and the sound it holds); the list starts closed
    void* mc = nullptr; intptr_t ml = mp->d(mp, 23, 0, 0, &mc, 0); std::string ms((const char*)mc, ml);
    AEffect* m2p = open_plugin();
    m2p->d(m2p, 24, 0, ml, (void*)ms.c_str(), 0);
    wait_for([&] { return disp(m2p, P_PRESET) == "My: Big Hall" && idle(m2p); }, 30);
    press(m2p, P_MP_LIST);
    wait_for([&] { return row(m2p, 0) == "Big Hall" && on(m2p, 0); }, 10);
    CHECK(disp(m2p, P_PRESET) == "My: Big Hall" && disp(m2p, P_MIX) == "20%" && row(m2p, 0) == "Big Hall" && on(m2p, 0),
          "a project reopens on it: [%s] mix %s, listed and in use: [%s]", disp(m2p, P_PRESET).c_str(), disp(m2p, P_MIX).c_str(), row(m2p, 0).c_str());
    m2p->d(m2p, 1, 0, 0, nullptr, 0);
    // renamed on a computer: RESCAN picks it up
    fs::rename(pdir / "Big Hall.lhzp", pdir / "Warm Big Room.lhzp");
    press(mp, P_RESCAN);
    wait_for([&] { return row(mp, 2) == "Warm Big Room"; }, 15);
    CHECK(row(mp, 0) == "Fluorescent Hall" && row(mp, 2) == "Warm Big Room" && !fs::exists(pdir / "Big Hall.lhzp"), "a file renamed on a computer shows after RESCAN: [%s] [%s]", row(mp, 0).c_str(), row(mp, 2).c_str());
    // a preset whose IR is gone: the settings apply, and it says so
    { std::ofstream f(pdir / "Lost IR.lhzp"); f << "liminal-hz-preset=1\nmix=55\nir_src=1\nir_path=/gone/Nowhere.wav\nir_display=Nowhere\nir_file=Nowhere.wav\n"; }
    press(mp, P_RESCAN);
    wait_for([&] { return title(mp) == "Presets 1-4 of 4"; }, 15);
    tap(mp, 2);                                                                // sorted: Fluorescent Hall, Fluorescent Hall 2, Lost IR, Warm Big Room
    wait_for([&] { return row(mp, 2) == "Lost IR" && disp(mp, P_MIX) == "55%"; }, 10);
    CHECK(row(mp, 2) == "Lost IR" && disp(mp, P_MIX) == "55%" && info() == "IR not found: Nowhere.wav", "an IR that is gone: [%s] mix %s [%s]", row(mp, 2).c_str(), disp(mp, P_MIX).c_str(), info().c_str());
    // the phone page drives the live plugin
    press(mp, P_MP_PHONE);
    wait_for([&] { return info().find("Phone: ") == 0; }, 5);
    std::string web = info();
    // (the address is the machine's LAN address when it has one -- a CI runner does -- else 127.0.0.1: accept any IPv4)
    const size_t colon = web.rfind(':');
    const bool shape = web.size() > 8 && web.compare(web.size() - 8, 8, "/presets") == 0 && colon != std::string::npos && colon > 7;
    bool ipv4 = shape;
    if (shape) { int dots = 0; for (size_t i = 7; i < colon; i++) { if (web[i] == '.') dots++; else if (web[i] < '0' || web[i] > '9') ipv4 = false; } ipv4 = ipv4 && dots == 3; }
    CHECK(ipv4, "NAME ON PHONE shows the address: [%s]", web.c_str());
    const std::string base = "http://127.0.0.1:" + (shape ? web.substr(colon + 1, web.size() - colon - 1 - 8) : std::string("0"));   // (always reachable from this machine)
    auto curl = [&](const std::string& args) { return system(("curl -s -m 5 -o /dev/null " + args).c_str()); };
    mp->setP(mp, P_MIX, 0.9f);
    curl("--data-urlencode 'name=Typed On Phone' " + base + "/presets/save");
    wait_for([&] { return fs::exists(pdir / "Typed On Phone.lhzp") && title(mp) == "Presets 1-4 of 5"; }, 10);
    CHECK(fs::exists(pdir / "Typed On Phone.lhzp") && title(mp) == "Presets 1-4 of 5" && disp(mp, P_PRESET) == "My: Typed On Phone",
          "a name typed on the phone saves the current sound under it: [%s] [%s]", title(mp).c_str(), disp(mp, P_PRESET).c_str());
    mp->setP(mp, P_MIX, 0.1f);
    curl("--data-urlencode 'name=Warm Big Room' " + base + "/presets/load");
    wait_for([&] { return disp(mp, P_PRESET) == "My: Warm Big Room" && disp(mp, P_MIX) == "20%"; }, 20);
    CHECK(disp(mp, P_PRESET) == "My: Warm Big Room" && disp(mp, P_MIX) == "20%", "Load on the phone applies it: [%s] mix %s", disp(mp, P_PRESET).c_str(), disp(mp, P_MIX).c_str());
    curl("--data-urlencode 'from=Typed On Phone' --data-urlencode 'to=Phone Preset' " + base + "/presets/rename");
    wait_for([&] { return fs::exists(pdir / "Phone Preset.lhzp"); }, 10);
    CHECK(fs::exists(pdir / "Phone Preset.lhzp") && !fs::exists(pdir / "Typed On Phone.lhzp"), "Rename on the phone");
    curl("--data-urlencode 'name=Phone Preset' " + base + "/presets/delete");
    wait_for([&] { return !fs::exists(pdir / "Phone Preset.lhzp"); }, 10);
    CHECK(!fs::exists(pdir / "Phone Preset.lhzp"), "Delete on the phone");
    { // the keyboard: SAVE and RENAME name a preset on the MPC's screen
      const char* K = "1234567890qwertyuiopasdfghjkl-?zxcvbnm'?";
      auto key = [&](char c) { return c == ' ' ? (int)P_KB_SPACE : P_KB_KEY1 + (int)(strchr(K, tolower(c)) - K); };
      const int SHIFT = P_KB_KEY1 + 30, DEL = P_KB_KEY1 + 39;
      auto tapk = [&](int i) { mp->setP(mp, i, 1.0f); play_paced(mp, 0.2); };   // a tap, then its flash runs out
      auto type = [&](const std::string& t) { for (char c : t) tapk(key(c)); };
      auto name = [&] { return disp(mp, P_KB_NAME); };
      auto kinfo = [&] { return disp(mp, P_KB_INFO); };
      press(mp, P_MP_LIST);
      const std::string before = disp(mp, P_PRESET);
      press(mp, P_MP_SAVE);
      CHECK(kb_on() && disp(mp, P_KB_TITLE) == "Name the new preset" && name() == "Big Hall|" && disp(mp, P_KB_OK) == "SAVE" &&
            disp(mp, key('q')) == "q" && disp(mp, SHIFT) == "abc" && disp(mp, DEL) == "DEL" && disp(mp, P_KB_SPACE) == "space",
            "SAVE: the keyboard, the IR's name to start from: [%s] [%s] [%s]", disp(mp, P_KB_TITLE).c_str(), name().c_str(), disp(mp, SHIFT).c_str());
      CHECK(disp(mp, P_PG_SHAPE) == "Off" && disp(mp, P_PG_ROOM) == "Off" && disp(mp, P_PG_SCAN) == "Off", "the keyboard covers the knob row too (no page on)");
      tap(mp, 0);
      CHECK(disp(mp, P_PRESET) == before && kb_on(), "while it's open, a list row loads nothing: [%s]", disp(mp, P_PRESET).c_str());
      press(mp, P_MP_DELETE); press(mp, P_MP_RENAME);
      CHECK(kb_on() && info() != "Tap DELETE again to delete it permanently" && disp(mp, P_KB_TITLE) == "Name the new preset", "nor do DELETE and RENAME");
      tapk(P_KB_CLEAR);
      CHECK(name() == "|" && disp(mp, SHIFT) == "Abc" && disp(mp, key('a')) == "A", "CLEAR: empty, and the first letter a capital: [%s] [%s]", name().c_str(), disp(mp, SHIFT).c_str());
      type("night bus");
      CHECK(name() == "Night Bus|" && kinfo() == "9 of 32 characters \xC2\xB7 SAVE keeps it", "typed, each word a capital: [%s] [%s]", name().c_str(), kinfo().c_str());
      // a tap lights its key; the plugin turns it off again and tells the host
      const int x = key('2'), a0 = n_automate;
      mp->setP(mp, x, 1.0f);
      const bool lit = mp->getP(mp, x) > 0.5f;
      play_paced(mp, 0.25);
      CHECK(lit && mp->getP(mp, x) < 0.5f && n_automate > a0 && name() == "Night Bus2|", "a tapped key lights, then goes dark (reported): %d %d", lit, n_automate - a0);
      mp->setP(mp, x, 1.0f); mp->setP(mp, x, 0.0f);       // one touch arriving twice: on, then off while lit
      play_paced(mp, 0.2);
      mp->setP(mp, x, 1.0f); mp->setP(mp, x, 1.0f);       // ...or twice at once
      play_paced(mp, 0.2);
      CHECK(name() == "Night Bus222|", "a touch MPC delivers twice types once: [%s]", name().c_str());
      echo_automate = true;                               // MPC writes back what the plugin reports: never a tap
      tapk(x); play_paced(mp, 0.2);
      echo_automate = false;
      CHECK(name() == "Night Bus2222|", "MPC writing back the key's state types nothing more: [%s]", name().c_str());
      for (int k = 0; k < 4; k++) tapk(DEL);
      CHECK(name() == "Night Bus|", "DEL: [%s]", name().c_str());
      tapk(SHIFT);
      CHECK(disp(mp, SHIFT) == "Abc" && mp->getP(mp, SHIFT) > 0.5f && disp(mp, key('a')) == "A", "SHIFT: the next letter a capital, and it stays lit");
      tapk(SHIFT);
      CHECK(disp(mp, SHIFT) == "ABC" && mp->getP(mp, SHIFT) > 0.5f && disp(mp, key('-')) == "_", "again: CAPS (and the symbols' others)");
      tapk(SHIFT);
      CHECK(disp(mp, SHIFT) == "abc" && mp->getP(mp, SHIFT) < 0.5f && disp(mp, key('a')) == "a", "again: lower case, dark");
      tapk(P_KB_SPACE); tapk(P_KB_SPACE);
      CHECK(name() == "Night Bus |" && disp(mp, SHIFT) == "Abc", "SPACE: one between words: [%s]", name().c_str());
      tapk(DEL);
      tapk(P_KB_CLEAR);
      for (char c : std::string("qwertyuiopasdfghjklzxcvbnm1234567")) mp->setP(mp, key(c), 1.0f);   // 33 different keys, quickly
      CHECK(disp(mp, P_KB_NAME).size() >= 2 && kinfo() == "A name can have up to 32 characters", "32 characters at most: [%s] [%s]", name().c_str(), kinfo().c_str());
      play_paced(mp, 0.2);
      tapk(P_KB_CLEAR);
      tapk(P_KB_OK);
      CHECK(kb_on() && kinfo() == "Type a name first", "SAVE with no name: [%s]", kinfo().c_str());
      type("night bus");
      mp->setP(mp, P_MIX, 0.42f);
      tapk(P_KB_OK);
      wait_for([&] { return !kb_on(); }, 10);
      wait_for([&] { return disp(mp, P_PRESET) == "My: Night Bus"; }, 10);
      CHECK(!kb_on() && fs::exists(pdir / "Night Bus.lhzp") && disp(mp, P_PRESET) == "My: Night Bus" && info() == "Saved: Night Bus" && menu(mp) == 2,
            "its SAVE keeps the sound under the name, and closes: [%s] [%s]", disp(mp, P_PRESET).c_str(), info().c_str());
      press(mp, P_MP_SAVE);
      tapk(P_KB_CLEAR); type("night bus");
      mp->setP(mp, P_MIX, 0.61f);
      tapk(P_KB_OK);
      wait_for([&] { return kinfo() != "Saving..."; }, 10);
      CHECK(kb_on() && kinfo() == "That name is used: tap SAVE again to replace it", "a name in use: it asks: [%s]", kinfo().c_str());
      tapk(P_KB_OK);
      wait_for([&] { return !kb_on(); }, 10);
      { std::ifstream f(pdir / "Night Bus.lhzp"); std::string t((std::istreambuf_iterator<char>(f)), {});
        CHECK(!kb_on() && t.find("mix=61") != std::string::npos, "SAVE again replaces it"); }
      press(mp, P_MP_RENAME);
      CHECK(kb_on() && disp(mp, P_KB_TITLE) == "Rename Night Bus" && name() == "Night Bus|" && disp(mp, P_KB_OK) == "RENAME",
            "RENAME: the selected preset's name: [%s] [%s]", disp(mp, P_KB_TITLE).c_str(), name().c_str());
      for (int k = 0; k < 3; k++) tapk(DEL);
      type("train");
      tapk(P_KB_OK);
      wait_for([&] { return !kb_on() && disp(mp, P_PRESET) == "My: Night Train"; }, 10);
      CHECK(!kb_on() && fs::exists(pdir / "Night Train.lhzp") && !fs::exists(pdir / "Night Bus.lhzp") && disp(mp, P_PRESET) == "My: Night Train" &&
            info() == "Renamed: Night Train", "its RENAME renames the file; still the one in use: [%s] [%s]", disp(mp, P_PRESET).c_str(), info().c_str());
      press(mp, P_MP_RENAME);
      tapk(P_KB_CLEAR); type("lost ir");
      tapk(P_KB_OK);
      wait_for([&] { return kinfo() != "Renaming..."; }, 10);
      CHECK(kb_on() && kinfo() == "That name is already used" && fs::exists(pdir / "Night Train.lhzp"), "not onto another preset: [%s]", kinfo().c_str());
      tapk(P_KB_CANCEL);
      CHECK(!kb_on() && info() == "Not renamed" && fs::exists(pdir / "Night Train.lhzp"), "CANCEL: [%s]", info().c_str());
      CHECK(disp(mp, P_PG_SHAPE) == "On" && mp->getP(mp, P_TABS1) == 1.0f, "closed: the tab's page is back");
      mp->setP(mp, key('a'), 1.0f);
      CHECK(!kb_on() && name() == "", "a key does nothing while the keyboard is closed");
      press(mp, P_MP_SAVE);
      press(mp, P_MENU_CLOSE);
      CHECK(!kb_on() && menu(mp) == 0, "the list's CLOSE closes the keyboard too");
      press(mp, P_MP_LIST); press(mp, P_MP_SAVE);
      const std::string ch = chunk_of(mp);
      CHECK(kb_on() && ch.find("kb") == std::string::npos, "the project keeps none of it");
      mp->d(mp, 24, 0, (intptr_t)ch.size() + 1, (void*)ch.c_str(), 0);
      CHECK(!kb_on(), "and a project opens with it closed");
    }
    mp->d(mp, 1, 0, 0, nullptr, 0);
    fs::remove_all(pdir, ec);
  }

  // projects
  press(a, P_IR_NEXT); wait_for([&] { return idle(a) && disp(a, P_IR) == "Small Hall"; });   // (a My IR: Init, then the edits)
  a->setP(a, P_MIX, 0.5f); a->setP(a, P_PREDELAY, 0.2f);
  wait_for([&] { return idle(a); });
  void* chunk = nullptr; intptr_t len = a->d(a, 23, 0, 0, &chunk, 0);
  std::string saved((const char*)chunk, len);
  AEffect* b = open_plugin();
  CHECK(b->d(b, 24, 0, len, (void*)saved.c_str(), 0) == 1, "a new instance accepts the project");
  wait_for([&] { return idle(b) && disp(b, P_IR) == "Small Hall"; });
  CHECK(disp(b, P_IR) == "Small Hall" && disp(b, P_MIX) == "50%" && disp(b, P_PREDELAY) == "50 ms",
        "and restores it: [%s], mix %s, pre-delay %s", disp(b, P_IR).c_str(), disp(b, P_MIX).c_str(), disp(b, P_PREDELAY).c_str());
  { // a project saved before the rename (state header "ir-reverb=1") still opens
    std::string old = "ir-reverb=1\n" + saved.substr(saved.find('\n') + 1);
    AEffect* o = open_plugin();
    CHECK(o->d(o, 24, 0, (intptr_t)old.size() + 1, (void*)old.c_str(), 0) == 1 && disp(o, P_MIX) == "50%",
          "a project from before the rename (\"ir-reverb=1\") opens: mix %s", disp(o, P_MIX).c_str());
    o->d(o, 1, 0, 0, nullptr, 0);
  }
  b->d(b, 1, 0, 0, nullptr, 0);
  fs::create_directories(m2 / "sdb1/Reverbs/Moved"); fs::copy_file(W + "/pcm24.wav", m2 / "sdb1/Reverbs/Moved/Small Hall.wav");
  setenv("MPCNAM_MEDIA", m2.c_str(), 1);
  AEffect* c = open_plugin();
  c->d(c, 24, 0, len, (void*)saved.c_str(), 0);
  wait_for([&] { return idle(c) && disp(c, P_IR) == "Small Hall"; });
  CHECK(disp(c, P_IR) == "Small Hall" && disp(c, P_IR_PACK) == "Moved", "on another card, in another folder: found by name ([%s] in [%s])", disp(c, P_IR).c_str(), disp(c, P_IR_PACK).c_str());
  c->d(c, 1, 0, 0, nullptr, 0);
  setenv("MPCNAM_MEDIA", m1.c_str(), 1);

  // TONE3000 (tools/test.sh runs tools/t3k_mock.py and sets MPCNAM_T3K_API)
  if (getenv("MPCNAM_T3K_API")) {
    AEffect* t = open_plugin();
    wait_for([&] { return idle(t); });
    press(t, P_IR_BROWSE);
    wait_for([&] { return disp(t, P_T3K_INFO).find("Open ") == 0; }, 5);
    std::string st = disp(t, P_T3K_INFO);
    CHECK(st.find("Open ") == 0, "BROWSE TONE3000 opens the phone page: [%s]", st.c_str());
    const std::string self = "http://127.0.0.1:" + std::string(getenv("MPCNAM_T3K_PORT"));
    std::string pagefile = (m1 / "page.html").string();
    if (system(("curl -s -o '" + pagefile + "' " + self + "/").c_str()) != 0) printf("   (curl failed)\n");
    std::string html; { std::ifstream f(pagefile); html.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()); }
    CHECK(html.find("Liminal Hz can load impulse responses (IRs) from TONE3000") != std::string::npos && html.find("Continue: space, outboard, pedal and experimental IRs") != std::string::npos,
          "the partnership splash, Continue to reverb IRs");
    CHECK(html.find("href='/presets'") != std::string::npos && html.find("class=wm1>LIMINAL") != std::string::npos && html.find("--amber:#d9b77a") != std::string::npos,
          "the home page: the Liminal Hz look (wordmark, palette) and a button to My Presets");
    std::string ppage = (m1 / "presets.html").string();
    if (system(("curl -s -o '" + ppage + "' " + self + "/presets").c_str()) != 0) printf("   (curl failed)\n");
    std::string ph; { std::ifstream f(ppage); ph.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()); }
    CHECK(ph.find("my presets") != std::string::npos && ph.find("href='/'") != std::string::npos && ph.find("class=wm1>LIMINAL") != std::string::npos,
          "the presets page: same look, and a way back home");
    const std::string fcode = (m1 / "font.code").string();
    if (system(("curl -s -o /dev/null -w '%{http_code}' " + self + "/font/regular.ttf > '" + fcode + "'").c_str()) != 0) printf("   (curl failed)\n");
    std::string fc; { std::ifstream f(fcode); std::getline(f, fc); }
    CHECK(fc == "200" || fc == "404", "the font route answers (%s: the font from the plugin folder, or the system font)", fc.c_str());
    if (system(("curl -s -L -o /dev/null '" + self + "/go?kind=space'").c_str()) != 0) printf("   (curl failed)\n");
    wait_for([&] { return idle(t) && disp(t, P_IR) == "Catacombs Far"; }, 60);
    CHECK(disp(t, P_IR) == "Catacombs Far" && disp(t, P_IR_PACK) == "Green-Wood Catacombs" && t->getP(t, P_IR_SRC) == 1 &&
          disp(t, P_IR_INFO).find("Space \xC2\xB7 IR \xC2\xB7 @tone3000") == 0,
          "downloaded (gears=space_outboard_pedal_experimental) and selected: [%s] [%s] [%s]", disp(t, P_IR).c_str(), disp(t, P_IR_PACK).c_str(), disp(t, P_IR_INFO).c_str());
    CHECK(fs::exists(m1 / "reverbs/TONE3000/Green-Wood Catacombs/tone3000.json"), "into the plugin's reverbs/TONE3000/<tone>/, with its attribution");
    t->d(t, 1, 0, 0, nullptr, 0);
  }

  // DELETE: one tap asks, a second within 4 s deletes the IR permanently
  {
    AEffect* x = open_plugin();
    wait_for([&] { return idle(x); });
    x->setP(x, P_SOURCE, 1.0f);
    for (int k = 0; k < 10 && disp(x, P_IR) != "Small Hall"; k++) { press(x, P_IR_NEXT); wait_for([&] { return idle(x); }); }
    press(x, P_IR_DELETE); press(x, P_IR_DELETE);              // (one touch MPC delivers twice: it only asks)
    CHECK(disp(x, P_IR) == "Small Hall" && disp(x, P_IR_INFO) == "Tap DELETE again to delete it permanently" &&
          fs::exists(m1 / "662522/reverbs/Halls/Small Hall.wav"), "one tap (even doubled) asks: [%s]", disp(x, P_IR_INFO).c_str());
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    press(x, P_IR_DELETE);
    bool searched = false;
    wait_for([&] { searched = searched || disp(x, P_IR_INFO) == "Searching..."; return disp(x, P_IR_INFO) == "Deleted"; }, 5);
    CHECK(!searched, "DELETE takes the IR out of the list without searching the cards again");
    CHECK(!fs::exists(m1 / "662522/reverbs/Halls/Small Hall.wav") && !fs::exists(m1 / "662522/Deleted"),
          "two taps: the IR is deleted permanently (info [%s])", disp(x, P_IR_INFO).c_str());
    wait_for([&] { return idle(x) && disp(x, P_IR) != "Small Hall"; }, 10);
    CHECK(disp(x, P_IR) != "Small Hall" && disp(x, P_IR) != "-", "the list moves on to [%s]", disp(x, P_IR).c_str());
    x->d(x, 1, 0, 0, nullptr, 0);
  }

  // the phone page's port: two instances each get one (the next port when it's taken); a page that closed itself
  // (idle) opens again
  if (getenv("MPCNAM_T3K_API")) {
    const int base = atoi(getenv("MPCNAM_T3K_PORT"));
    auto fetch = [&](int port) {
      std::string f = (fs::temp_directory_path() / ("port_page_" + std::to_string(port) + "_" + tag)).string();
      std::remove(f.c_str());
      if (system(("curl -s -m 5 -o '" + f + "' http://127.0.0.1:" + std::to_string(port) + "/").c_str()) != 0) return std::string();
      std::ifstream in(f); std::string h((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      std::remove(f.c_str());
      return h;
    };
    AEffect* p1 = open_plugin(); AEffect* p2 = open_plugin();
    wait_for([&] { return idle(p1) && idle(p2); });
    press(p1, P_IR_BROWSE); press(p2, P_IR_BROWSE);
    wait_for([&] { return disp(p1, P_T3K_INFO).find("Open ") == 0 && disp(p2, P_T3K_INFO).find("Open ") == 0; }, 5);
    const std::string s1 = disp(p1, P_T3K_INFO), s2 = disp(p2, P_T3K_INFO);
    CHECK(s1 == "Open 127.0.0.1:" + std::to_string(base) && s2 == "Open 127.0.0.1:" + std::to_string(base + 1),
          "two instances, two pages: [%s] [%s]", s1.c_str(), s2.c_str());
    CHECK(fetch(base).find("can load impulse responses (IRs) from TONE3000") != std::string::npos && fetch(base + 1).find("can load impulse responses (IRs) from TONE3000") != std::string::npos,
          "both pages answer");
    p2->d(p2, 1, 0, 0, nullptr, 0); p1->d(p1, 1, 0, 0, nullptr, 0);
    setenv("MPCNAM_T3K_IDLE", "1", 1);
    AEffect* p3 = open_plugin();
    wait_for([&] { return idle(p3); });
    press(p3, P_IR_BROWSE);
    wait_for([&] { return disp(p3, P_T3K_INFO) == "Page closed"; }, 6);
    CHECK(disp(p3, P_T3K_INFO) == "Page closed" && fetch(base).empty(), "an idle page closes itself: [%s]", disp(p3, P_T3K_INFO).c_str());
    press(p3, P_IR_BROWSE);
    wait_for([&] { return disp(p3, P_T3K_INFO).find("Open ") == 0; }, 5);
    CHECK(disp(p3, P_T3K_INFO).find("Open ") == 0 && fetch(base).find("can load impulse responses (IRs) from TONE3000") != std::string::npos,
          "and opens again with the next press: [%s]", disp(p3, P_T3K_INFO).c_str());
    p3->d(p3, 1, 0, 0, nullptr, 0);
    unsetenv("MPCNAM_T3K_IDLE");
  }

  // browsing while audio runs on another thread
  AEffect* d = open_plugin();
  fs::create_directories(m1 / "662522/reverbs/Long");
  fs::copy_file(W + "/long7s.wav", m1 / "662522/reverbs/Long/Long Hall.wav", fs::copy_options::overwrite_existing);
  d->setP(d, P_RESCAN, 1.0f);
  wait_for([&] { return idle(d); });
  {   // a 7 s IR (over the 5 s cap) at Decay 300%: this crashed the MPC (the reshaping overran its frames)
    d->setP(d, P_SOURCE, 1.0f);
    for (int k = 0; k < 40 && disp(d, P_IR) != "Long Hall"; k++) { press(d, P_IR_NEXT); wait_for([&] { return idle(d); }); }
    d->setP(d, P_DECAY, 1.0f);
    wait_for([&] { return idle(d); });
    for (int j = 0; j < 20; j++) { d->setP(d, P_DECAY, (j % 2) ? 1.0f : 0.6f + 0.02f * j); std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
    wait_for([&] { return idle(d); }, 20);
    d->setP(d, P_DECAY, 1.0f);
    wait_for([&] { return idle(d); }, 20);
    CHECK(disp(d, P_IR) == "Long Hall" && disp(d, P_DECAY) == "300%" && tail_rms(d, nullptr) > 0,
          "a 7 s IR at Decay 300%% (turned fast on the way): [%s] [%s] [%s]", disp(d, P_IR).c_str(), disp(d, P_DECAY).c_str(), disp(d, P_IR_INFO).c_str());
  }
  {   // LONG IR: the 20 s quality. Gen 1: two taps turn it on (the first warns), one turns it off; Gen 2: always on
    d->setP(d, P_DECAY, 0.2f);                                  // (Decay 100%: the 7 s IR as recorded)
    d->setP(d, P_MIX, 1.0f);
    wait_for([&] { return idle(d); }, 30);
#if defined(LIMINAL_GEN2)
    press(d, P_LONG_IR_TAP);
    CHECK(d->getP(d, P_LONG_IR) == 1.0f && disp(d, P_LONG_IR_INFO) == "Gen 2 \xC2\xB7 always on",
          "Gen 2: LONG IR is always on [%s]", disp(d, P_LONG_IR_INFO).c_str());
    wait_for([&] { return idle(d); }, 60);
    CHECK(late_rms(d) > 1e-5, "Gen 2: the 7 s IR plays past 5 s (rms %.2g at 5.5-6.5 s)", late_rms(d));
#else
    const std::string off = disp(d, P_LONG_IR_INFO);
    const double cut = late_rms(d);
    CHECK(d->getP(d, P_LONG_IR) == 0.0f && off == "Off \xC2\xB7 IRs up to 5 s" && cut < 1e-6,
          "LONG IR off by default: [%s], the 7 s IR stops at 5 s (rms %.2g at 5.5-6.5 s)", off.c_str(), cut);
    d->setP(d, P_LONG_IR, 1.0f);                                // the page's button: the setting itself, one tap
    const std::string on = disp(d, P_LONG_IR_INFO);
    wait_for([&] { return idle(d); }, 60);
    const double longer = late_rms(d);
    CHECK(d->getP(d, P_LONG_IR) == 1.0f && on == "On \xC2\xB7 CPU heavy \xC2\xB7 20 s" && longer > 1e-5,
          "LONG IR, one tap: on [%s], the 7 s IR plays past 5 s (rms %.2g)", on.c_str(), longer);
    const std::string st = chunk_of(d);
    CHECK(st.find("long_ir=1\n") != std::string::npos && st.find("long_ir_info") == std::string::npos,
          "LONG IR is saved in the project (and its status line isn't)");
    d->setP(d, P_LONG_IR, 0.0f);
    CHECK(d->getP(d, P_LONG_IR) == 0.0f && disp(d, P_LONG_IR_INFO) == "Off \xC2\xB7 IRs up to 5 s",
          "LONG IR, a tap while on: off at once [%s]", disp(d, P_LONG_IR_INFO).c_str());
    press(d, P_LONG_IR_TAP); press(d, P_LONG_IR_TAP);           // the old tap parameter: a toggle; a tap arriving twice is one
    const bool tap_on = d->getP(d, P_LONG_IR) == 1.0f;
    std::this_thread::sleep_for(std::chrono::milliseconds(350));
    press(d, P_LONG_IR_TAP);
    CHECK(tap_on && d->getP(d, P_LONG_IR) == 0.0f, "LONG IR's tap parameter: one tap on (a doubled event counts once), the next off");
    {   // a project with LONG IR on turns it on with no warning; Init and factory presets leave it as it is
      AEffect* q = open_plugin();
      const std::string ch = "echo-vault=1\nmix=40\nlong_ir=1\nir_path=\nir_display=\nir_file=\n";
      q->d(q, 24, 0, (intptr_t)ch.size() + 1, (void*)ch.c_str(), 0);
      const bool restored = q->getP(q, P_LONG_IR) == 1.0f;
      q->setP(q, P_PRESET, 0.0f);                               // Init
      q->setP(q, P_PRESET, 3.0f / kPresets);                    // Fluorescent Hall
      CHECK(restored && q->getP(q, P_LONG_IR) == 1.0f && disp(q, P_LONG_IR_INFO) == "On \xC2\xB7 CPU heavy \xC2\xB7 20 s",
            "LONG IR from a project (no warning), kept by Init and a factory preset [%s]", disp(q, P_LONG_IR_INFO).c_str());
      wait_for([&] { return idle(q); }, 30);
      q->d(q, 1, 0, 0, nullptr, 0);
    }
    d->setP(d, P_LONG_IR, 0.0f);
#endif
    d->setP(d, P_MIX, 0.3f);
    wait_for([&] { return idle(d); }, 30);
  }
  {   // SHAPE / ROOM, Distance and Damping
    AEffect* q = open_plugin();
    wait_for([&] { return idle(q); });
    q->setP(q, P_PRESET, 3.0f / kPresets);                      // Fluorescent Hall
    wait_for([&] { return idle(q) && disp(q, P_IR) == "Fluorescent Hall"; }, 30);
    auto pages = [&] { std::string r; for (int k = 0; k < 3; k++) r += q->getP(q, P_PG_SHAPE + k) > 0.5f ? '1' : '0';
                       r += '/'; for (int k = 0; k < 3; k++) r += q->getP(q, P_TABS1 + k) > 0.5f ? '1' : '0'; return r; };
    CHECK(disp(q, P_TAB) == "Shape" && pages() == "100/100" && disp(q, P_TABS1 + 1) == "ROOM" && disp(q, P_DISTANCE) == "50%" && disp(q, P_DAMPING) == "0%",
          "opens on SHAPE (page and lit tab: %s); Distance 50%%, Damping 0%%", pages().c_str());
    q->setP(q, P_TABS1 + 2, 1.0f);
    CHECK(disp(q, P_TAB) == "Scan" && pages() == "001/001", "the SCAN tab: its page, and its tile lit (%s)", pages().c_str());
    q->setP(q, P_TABS1 + 2, 0.0f);                              // tapped again (MPC switches the lit tile off): still SCAN
    play_paced(q, 0.1);
    CHECK(pages() == "001/001", "tapped again: still SCAN, lit (%s)", pages().c_str());
    q->setP(q, P_TABS1 + 1, 1.0f); q->setP(q, P_TABS1 + 0, 0.0f); q->setP(q, P_TABS1 + 1, 0.0f);   // quick taps: the last one counts
    play_paced(q, 0.1);
    CHECK(disp(q, P_TAB) == "Room" && pages() == "010/010", "quick taps: the last tab (%s)", pages().c_str());
    echo_automate = true;                                       // MPC writing back the plugin's lights changes nothing
    q->setP(q, P_TABS1 + 2, 1.0f); play_paced(q, 0.2); q->setP(q, P_TABS1 + 1, 1.0f); play_paced(q, 0.2);
    echo_automate = false;
    CHECK(pages() == "010/010", "MPC's write-back of the tabs' lights: still ROOM (%s)", pages().c_str());
    const std::string son0 = disp(q, P_SONICS);
    q->setP(q, P_DAMPING, 1.0f);
    wait_for([&] { return idle(q) && disp(q, P_SONICS) != son0; }, 30);
    const std::string son1 = disp(q, P_SONICS);
    CHECK(son1 != son0 && son1.find("airy") == std::string::npos, "DAMPING prepares the IR again, darker: [%s] -> [%s]", son0.c_str(), son1.c_str());
    q->setP(q, P_DISTANCE, 0.0f);
    wait_for([&] { return idle(q) && disp(q, P_SONICS) != son1; }, 30);
    CHECK(disp(q, P_DISTANCE) == "0%" && disp(q, P_SONICS) != son1, "DISTANCE too: [%s]", disp(q, P_SONICS).c_str());
    q->setP(q, P_SCAN, 1.0f); q->setP(q, P_SCAN_POS, 0.25f); q->setP(q, P_SCAN_TEX, 0.6f); q->setP(q, P_SCAN_MIX, 0.8f);
    play_paced(q, 0.3);
    CHECK(disp(q, P_SCAN) == "On" && disp(q, P_SCAN_POS) == "25%" && disp(q, P_SCAN_TEX) == "60%" && disp(q, P_SCAN_MIX) == "80%" &&
          disp(q, P_PLAYHEAD) == std::to_string(1 + (int)std::lround(0.25 * 23)), "SCAN on: Position, Texture, Amount; the glow at the position [%s]", disp(q, P_PLAYHEAD).c_str());
    const std::string st = chunk_of(q);
    CHECK(st.find("\nscan_pos=25\n") != std::string::npos && st.find("\nscan_tex=60\n") != std::string::npos &&
          st.find("\nscan_mix=80\n") != std::string::npos && st.find("\nscan=") == std::string::npos,
          "the project keeps SCAN's knobs, not the switch");
    CHECK(st.find("\ndamping=100\n") != std::string::npos && st.find("\ndistance=0\n") != std::string::npos && st.find("tab=") == std::string::npos &&
          st.find("rpage") == std::string::npos, "the project keeps Distance and Damping, not the tab");
    AEffect* r = open_plugin();
    r->d(r, 24, 0, (intptr_t)st.size() + 1, (void*)st.c_str(), 0);
    wait_for([&] { return idle(r); }, 30);
    CHECK(disp(r, P_DAMPING) == "100%" && disp(r, P_DISTANCE) == "0%" && disp(r, P_TAB) == "Shape" && disp(r, P_SCAN_TEX) == "60%" &&
          disp(r, P_SCAN) == "Off", "...and gives them back (on SHAPE, not scanning)");
    r->d(r, 1, 0, 0, nullptr, 0);
    q->setP(q, P_PRESET, 2.0f / kPresets);
    wait_for([&] { return idle(q); }, 30);
    CHECK(disp(q, P_DAMPING) == "0%" && disp(q, P_DISTANCE) == "50%" && disp(q, P_TAB) == "Room" && disp(q, P_SCAN_TEX) == "0%" &&
          disp(q, P_SCAN_MIX) == "100%" && disp(q, P_SCAN) == "On", "a factory preset: as recorded (the tab and the SCAN switch stay)");
    {                                                           // SCAN's modes: PAD's knobs or GRAINS', PITCH in both
      auto modes = [&] { return std::string(q->getP(q, P_PG_SCAN_PAD) > 0.5f ? "P" : "-") + (q->getP(q, P_PG_SCAN_GRAINS) > 0.5f ? "G" : "-"); };
      CHECK(modes() == "--", "on ROOM: neither of SCAN's mode pages (%s)", modes().c_str());
      q->setP(q, P_TABS1 + 2, 1.0f); play_paced(q, 0.1);
      CHECK(modes() == "P-" && disp(q, P_SCAN_MODE) == "Off", "the SCAN tab: PAD's knobs (%s)", modes().c_str());
      q->setP(q, P_SCAN_MODE, 1.0f); play_paced(q, 0.1);
      CHECK(modes() == "-G" && disp(q, P_SCAN_MODE) == "On", "GRAINS: its knobs instead (%s)", modes().c_str());
      q->setP(q, P_SCAN_PITCH, 31.4f / 48.0f); q->setP(q, P_GRAIN_SIZE, 0.0f); q->setP(q, P_GRAIN_SPRAY, 0.5f); q->setP(q, P_GRAIN_DENSITY, 0.9f); q->setP(q, P_GRAIN_DIRECT, 0.4f);
      play_paced(q, 0.3);
      CHECK(disp(q, P_SCAN_PITCH) == "+7.4 st" && disp(q, P_GRAIN_SIZE) == "30 ms" && disp(q, P_GRAIN_SPRAY) == "50%" && disp(q, P_GRAIN_DENSITY) == "90%",
            "PITCH: any value (tenths shown) [%s], SIZE in ms [%s]", disp(q, P_SCAN_PITCH).c_str(), disp(q, P_GRAIN_SIZE).c_str());
      auto lit = [&](int t) { return q->getP(q, P_SW1 + t) > 0.5f; };
      CHECK(q->getP(q, P_PG_INFO) < 0.5f, "the SCAN tab: the sonics line hidden (its tiles are there)");
      q->setP(q, P_TABS1, 1.0f); play_paced(q, 0.1);
      CHECK(q->getP(q, P_PG_INFO) > 0.5f, "SHAPE: the sonics line back");
      q->setP(q, P_TABS1 + 2, 1.0f); play_paced(q, 0.1);
      CHECK(disp(q, P_SW1) == "SCAN" && disp(q, P_SW1 + 1) == "GRAINS" && disp(q, P_SW1 + 2) == "SNAP" && disp(q, P_SW1 + 3) == "SYNC" &&
            lit(1) && !lit(2) && !lit(3), "the switch tiles: SCAN / GRAINS / SNAP / SYNC, GRAINS lit, SNAP and SYNC not");
      q->setP(q, P_SW1 + 3, 1.0f); play_paced(q, 0.1);
      const std::string n90 = disp(q, P_GRAIN_DENSITY);
      q->setP(q, P_GRAIN_DENSITY, 0.4f); play_paced(q, 0.1);
      const std::string n40 = disp(q, P_GRAIN_DENSITY);
      CHECK(lit(3) && n90 == "1/32" && n40 == "1/8", "SYNC's tile: DENSITY becomes a note value [%s at 90%%, %s at 40%%]", n90.c_str(), n40.c_str());
      q->setP(q, P_SW1 + 3, 1.0f); play_paced(q, 0.1);
      CHECK(!lit(3) && disp(q, P_GRAIN_DENSITY) == "40%", "SYNC off: DENSITY in %% again [%s]", disp(q, P_GRAIN_DENSITY).c_str());
      q->setP(q, P_GRAIN_DENSITY, 0.9f); play_paced(q, 0.05);
      q->setP(q, P_SW1 + 2, 1.0f); play_paced(q, 0.1);
      CHECK(lit(2) && disp(q, P_PITCH_SNAP) == "On" && disp(q, P_SCAN_PITCH) == "+7 st", "SNAP's tile: on, PITCH in whole semitones [%s]", disp(q, P_SCAN_PITCH).c_str());
      q->setP(q, P_SW1 + 2, 1.0f); play_paced(q, 0.1);
      CHECK(!lit(2) && disp(q, P_SCAN_PITCH) == "+7.4 st", "a second tap: SNAP off again [%s]", disp(q, P_SCAN_PITCH).c_str());
      q->setP(q, P_SW1 + 2, 1.0f); q->setP(q, P_SW1 + 2, 1.0f); const bool twice = lit(2); play_paced(q, 0.1);
      CHECK(twice && lit(2), "one tap written twice at once (a host's repeat): one flip, SNAP on");   // (SDK host_sim's sweep)
      q->setP(q, P_SW1 + 2, 0.0f); play_paced(q, 0.1);
      CHECK(!lit(2), "the next tap (any value): SNAP off");
      {                                                        // GRAINS on while SCAN is off: SCAN comes on with it
        const bool scan0 = lit(0);
        auto tap = [&](int t) { q->setP(q, P_SW1 + t, 1.0f); play_paced(q, 0.1); };
        if (scan0) tap(0);
        tap(1);                                                  // GRAINS off (SCAN stays off)
        CHECK(!lit(0) && !lit(1), "GRAINS off, SCAN off");
        tap(1);
        CHECK(lit(1) && lit(0) && q->getP(q, P_SCAN) > 0.5f, "GRAINS on with SCAN off: SCAN comes on too");
        tap(1);
        CHECK(!lit(1) && !lit(0), "GRAINS off again: the SCAN it brought goes off too (not over to PAD)");
        tap(1); tap(0); tap(0);                                  // GRAINS brings SCAN; SCAN tapped off and on: it's yours
        tap(1);
        CHECK(!lit(1) && lit(0), "SCAN tapped since: GRAINS off leaves SCAN on (PAD)");
        tap(1);
        CHECK(lit(1) && lit(0), "GRAINS on again, SCAN on");
        if (!scan0) tap(0);
        CHECK(lit(0) == scan0 && lit(1), "back as it was");
      }
      auto sparks = [&] { int g = 0; for (int c = 0; c < 12; c++) g += (int)lroundf(q->getP(q, P_SPARK0 + c) * 23) % 8 ? 1 : 0; return g; };
      const bool was = q->getP(q, P_SCAN) > 0.5f;
      if (!was) { q->setP(q, P_SW1, 1.0f); }
      auto play_tone = [&](double secs) {                      // a 220 Hz tone, at MPC's pace
        std::vector<float> l(128), r(128), ol(128), orr(128); static long t = 0;
        const auto t0 = std::chrono::steady_clock::now();
        for (long b = 0; b < (long)(secs * 44100 / 128); b++) {
          std::this_thread::sleep_until(t0 + std::chrono::microseconds((long long)(b * 128 * 1e6 / 44100)));
          for (int i = 0; i < 128; i++, t++) l[i] = r[i] = 0.2f * (float)std::sin(2 * M_PI * 220 * t / 44100.0);
          float* in[2] = {l.data(), r.data()}; float* out[2] = {ol.data(), orr.data()};
          q->pr(q, in, out, 128);
        }
      };
      play_tone(0.8);
      const int on_cols = sparks();
      CHECK(q->getP(q, P_SCAN) > 0.5f && lit(0) && on_cols > 0, "SCAN's tile on, GRAINS playing a tone: streaks under the painting (%d columns)", on_cols);
      play_paced(q, 6.5);                                       // silence: the grains read silence after the ring's 6 s
      CHECK(sparks() == 0, "the sound stopped: the streaks go too (%d columns)", sparks());
      play_tone(0.8);
      q->setP(q, P_SW1, 1.0f); play_paced(q, 0.4);
      CHECK(q->getP(q, P_SCAN) < 0.5f && !lit(0) && sparks() == 0, "SCAN's tile again: off, no streaks (%d)", sparks());
      if (was) { q->setP(q, P_SW1, 1.0f); play_paced(q, 0.1); }
      q->setP(q, P_GRAIN_AIR, 0.35f); play_paced(q, 0.1);
      q->setP(q, P_SCAN_PITCH, 0.5f); q->setP(q, P_GRAIN_SIZE, 1.0f); play_paced(q, 0.1);
      CHECK(disp(q, P_SCAN_PITCH) == "0 st" && disp(q, P_GRAIN_SIZE) == "500 ms", "PITCH centre [%s], SIZE full [%s]", disp(q, P_SCAN_PITCH).c_str(), disp(q, P_GRAIN_SIZE).c_str());
      q->setP(q, P_SCAN_PITCH, 0.0f); play_paced(q, 0.1);
      const std::string gs = chunk_of(q);
      CHECK(gs.find("\nscan_mode=1\n") != std::string::npos && gs.find("\nscan_pitch=-24\n") != std::string::npos &&
            gs.find("\ngrain_size=500\n") != std::string::npos && gs.find("\ngrain_density=90\n") != std::string::npos && gs.find("\ngrain_direct=40\n") != std::string::npos &&
            gs.find("\ngrain_air=35\n") != std::string::npos && gs.find("\npitch_snap=0\n") != std::string::npos && gs.find("\ngrain_sync=0\n") != std::string::npos &&
            gs.find("pg_scan") == std::string::npos && gs.find("sw_") == std::string::npos && gs.find("spark_") == std::string::npos, "the project keeps the mode and its knobs, not the pages");
      q->setP(q, P_MP_SAVE, 1.0f); play_paced(q, 0.2);
      const std::string under = modes();
      q->setP(q, P_KB_CANCEL, 1.0f); play_paced(q, 0.2);
      CHECK(under == "--" && modes() == "-G", "the keyboard covers both mode pages (%s), CANCEL brings GRAINS back (%s)", under.c_str(), modes().c_str());
      q->setP(q, P_PRESET, 2.0f / kPresets);
      wait_for([&] { return idle(q); }, 30);
      CHECK(disp(q, P_SCAN_MODE) == "Off" && disp(q, P_SCAN_PITCH) == "0 st" && disp(q, P_GRAIN_SIZE) == "150 ms" && disp(q, P_GRAIN_DIRECT) == "0%" && disp(q, P_GRAIN_AIR) == "0%" && modes() == "P-",
            "a factory preset: PAD, PITCH 0, the grain knobs at their defaults (%s)", modes().c_str());
    }
    q->setP(q, P_DAMPING, 0.4f); q->setP(q, P_PRESET, 0.0f);   // Init
    wait_for([&] { return idle(q); }, 30);
    CHECK(disp(q, P_DAMPING) == "0%" && disp(q, P_DISTANCE) == "50%", "Init: as recorded");
    q->d(q, 1, 0, 0, nullptr, 0);
  }
  {   // END SYNC and FREEZE
    AEffect* q = open_plugin();
    wait_for([&] { return idle(q); });
    q->setP(q, P_PRESET, 1.0f / kPresets);                      // Empty Mall
    wait_for([&] { return idle(q) && disp(q, P_IR) == "Empty Mall"; }, 30);
    q->setP(q, P_MIX, 1.0f); q->setP(q, P_PREDELAY, 0.0f);
    std::vector<float> l(128), ol(128), orr(128);
    auto block = [&](float level, std::mt19937* g) {            // one block at MPC's pace; returns its output's rms
      std::normal_distribution<float> nd(0, 1);
      for (int i = 0; i < 128; i++) l[i] = g ? level * nd(*g) : 0.0f;
      float* in[2] = {l.data(), l.data()}; float* out[2] = {ol.data(), orr.data()};
      q->pr(q, in, out, 128);
      std::this_thread::sleep_for(std::chrono::microseconds(2900));
      double e = 0; for (int i = 0; i < 128; i++) e += (double)ol[i] * ol[i] + (double)orr[i] * orr[i];
      return std::sqrt(e / 256);
    };
    auto tail_end = [&] {                                       // a click: how long until its reverb is over (samples)
      for (int b = 0; b < 2400; b++) block(0, nullptr);
      long last = -1;
      for (long b = 0; b < (long)(3.0 * 44100 / 128); b++) {
        std::fill(l.begin(), l.end(), 0.0f); if (b == 0) l[0] = 1.0f;
        float* in[2] = {l.data(), l.data()}; float* out[2] = {ol.data(), orr.data()};
        q->pr(q, in, out, 128);
        std::this_thread::sleep_for(std::chrono::microseconds(2900));
        for (int i = 0; i < 128; i++) if (std::fabs(ol[i]) > 1e-6f || std::fabs(orr[i]) > 1e-6f) last = b * 128 + i;
      }
      return last;
    };
    const long whole = tail_end();
    host_tempo = 120;
    q->setP(q, P_LENGTH_SYNC, 1.0f);
    q->setP(q, P_LENGTH, 4.0f / 14);                            // 1/8
    play_paced(q, 0.6); wait_for([&] { return idle(q); }, 10);
    const long e120 = tail_end();
    const std::string n8 = disp(q, P_LENGTH);
    host_tempo = 60;
    play_paced(q, 0.6); wait_for([&] { return idle(q); }, 10);
    const long e60 = tail_end();
    CHECK(n8 == "1/8" && whole > 44100 && e120 > 9000 && e120 <= 11025 + 700 && e60 > 2 * 9000 && e60 <= 22050 + 700,
          "END SYNC [%s]: the reverb ends after %ld samples at 120 BPM (250 ms, and the filters ring out), %ld at 60 (500 ms); unsynced %ld",
          n8.c_str(), e120, e60, whole);
    q->setP(q, P_LENGTH, 1.0f);
    CHECK(disp(q, P_LENGTH) == "4 bars", "END's top: [%s]", disp(q, P_LENGTH).c_str());
    std::string st = chunk_of(q);
    CHECK(st.find("\nlength_sync=1\n") != std::string::npos, "END SYNC is saved in the project");
    q->setP(q, P_PRESET, 2.0f / kPresets);
    wait_for([&] { return idle(q); }, 30);
    CHECK(disp(q, P_LENGTH_SYNC) == "Off" && disp(q, P_LENGTH).find('%') != std::string::npos, "a factory preset: END SYNC off [%s]", disp(q, P_LENGTH).c_str());
    host_tempo = 0;
    q->setP(q, P_PRESET, 1.0f / kPresets);
    wait_for([&] { return idle(q) && disp(q, P_IR) == "Empty Mall"; }, 30);
    q->setP(q, P_MIX, 1.0f);
    // FREEZE: noise, frozen, then silence: the reverb stays
    std::mt19937 g(5);
    for (int b = 0; b < 344; b++) block(0.2f, &g);              // 1 s of noise
    double before = 0; for (int b = 0; b < 8; b++) before += block(0.2f, &g) / 8;
    q->setP(q, P_FREEZE, 1.0f);
    for (int b = 0; b < 344; b++) block(0, nullptr);
    double held = 0; for (int b = 0; b < 344; b++) held += block(0, nullptr) / 344;
    for (int b = 0; b < 344 * 3; b++) block(0, nullptr);
    double later = 0; for (int b = 0; b < 344; b++) later += block(0, nullptr) / 344;
    CHECK(disp(q, P_FREEZE) == "On" && held > 0.5 * before && held < 2 * before && std::fabs(20 * std::log10(later / held)) < 1.0,
          "FREEZE: the reverb held (%.1f dB of it before; %+.2f dB 3 s later)", 20 * std::log10(held / before), 20 * std::log10(later / held));
    q->setP(q, P_PRESET, 2.0f / kPresets);
    wait_for([&] { return idle(q); }, 30);
    CHECK(disp(q, P_FREEZE) == "On", "a preset doesn't let go of FREEZE (it's a switch, not a setting)");
    st = chunk_of(q);
    CHECK(st.find("freeze") == std::string::npos, "FREEZE isn't saved in the project");
    q->d(q, 24, 0, (intptr_t)st.size() + 1, (void*)st.c_str(), 0);
    CHECK(disp(q, P_FREEZE) == "Off", "a project opens unfrozen");
    q->setP(q, P_FREEZE, 0.0f);
    for (int b = 0; b < 344 * 3; b++) block(0, nullptr);
    double gone = 0; for (int b = 0; b < 100; b++) gone += block(0, nullptr) / 100;
    CHECK(gone < 1e-3 * held, "let go: the pad fades away (%.0f dB)", 20 * std::log10(std::max(1e-12, gone) / held));
    q->d(q, 1, 0, 0, nullptr, 0);
  }
  {   // Duck and SYNC: in projects and My Presets, off after Init or a factory preset; SYNC follows the host's tempo
    AEffect* q = open_plugin();
    wait_for([&] { return idle(q); });
    q->setP(q, P_PRESET, 1.0f / kPresets);                      // Empty Mall
    wait_for([&] { return idle(q) && disp(q, P_IR) == "Empty Mall"; }, 30);
    CHECK(disp(q, P_DUCK) == "0%" && disp(q, P_PREDELAY_SYNC) == "Off", "Duck and SYNC start off: [%s] [%s]",
          disp(q, P_DUCK).c_str(), disp(q, P_PREDELAY_SYNC).c_str());
    q->setP(q, P_MIX, 1.0f);
    auto onset = [&] {                                          // where a click's reverb starts (samples), mix 100%
      std::vector<float> l(128), ol(128), orr(128);
      for (int b = 0; b < 2400; b++) { std::fill(l.begin(), l.end(), 0.0f);   // (7 s of silence: the last click's tail gone)
        float* in[2] = {l.data(), l.data()}; float* out[2] = {ol.data(), orr.data()}; q->pr(q, in, out, 128); }
      for (long b = 0; b < (long)(2.5 * 44100 / 128); b++) {
        std::fill(l.begin(), l.end(), 0.0f); if (b == 0) l[0] = 1.0f;
        float* in[2] = {l.data(), l.data()}; float* out[2] = {ol.data(), orr.data()};
        q->pr(q, in, out, 128);
        std::this_thread::sleep_for(std::chrono::microseconds(2900));   // (real time: the tail's worker keeps up, as on MPC)
        for (int i = 0; i < 128; i++) if (std::fabs(ol[i]) > 1e-4f || std::fabs(orr[i]) > 1e-4f) return b * 128 + i;
      }
      return -1L;
    };
    q->setP(q, P_PREDELAY, 0.0f);
    const long base = onset();
    host_tempo = 100;
    q->setP(q, P_PREDELAY_SYNC, 1.0f);
    q->setP(q, P_PREDELAY, 1.0f);                               // the knob's top: 1/4
    const long q100 = onset() - base;
    const std::string n100 = disp(q, P_PREDELAY);
    host_tempo = 150;
    const long q150 = onset() - base;
    q->setP(q, P_PREDELAY, 0.8f);                               // 1/8
    const long e150 = onset() - base;
    const std::string n8 = disp(q, P_PREDELAY);
    CHECK(n100 == "1/4" && n8 == "1/8" && std::labs(q100 - 26460) <= 2 && std::labs(q150 - 17640) <= 2 && std::labs(e150 - 8820) <= 2,
          "SYNC: [%s] at 100 BPM %ld samples (600 ms), at 150 BPM %ld (400 ms); [%s] %ld (200 ms)", n100.c_str(), q100, q150, n8.c_str(), e150);
    host_tempo = 0;
    CHECK(disp(q, P_PREDELAY).find("1/8") == 0, "a host without a tempo: the note at 120 BPM [%s]", disp(q, P_PREDELAY).c_str());
    q->setP(q, P_DUCK, 0.4f);
    const std::string st = chunk_of(q);
    CHECK(disp(q, P_DUCK) == "40%" && st.find("\nduck=40\n") != std::string::npos && st.find("\npredelay_sync=1\n") != std::string::npos,
          "Duck [%s] and SYNC are saved in the project", disp(q, P_DUCK).c_str());
    AEffect* r = open_plugin();                                 // ... and come back with it
    r->d(r, 24, 0, (intptr_t)st.size() + 1, (void*)st.c_str(), 0);
    CHECK(disp(r, P_DUCK) == "40%" && disp(r, P_PREDELAY_SYNC) == "On" && disp(r, P_PREDELAY).find("1/8") == 0,
          "a project reopens with Duck %s, SYNC %s, Pre-delay [%s]", disp(r, P_DUCK).c_str(), disp(r, P_PREDELAY_SYNC).c_str(), disp(r, P_PREDELAY).c_str());
    wait_for([&] { return idle(r); }, 30);
    r->d(r, 1, 0, 0, nullptr, 0);
    q->setP(q, P_PRESET, 4.0f / kPresets);                      // a factory preset: both off
    const bool fp = disp(q, P_DUCK) == "0%" && disp(q, P_PREDELAY_SYNC) == "Off" && disp(q, P_PREDELAY).find(" ms") != std::string::npos;
    q->setP(q, P_DUCK, 0.4f); q->setP(q, P_PREDELAY_SYNC, 1.0f);
    q->setP(q, P_PRESET, 0.0f);                                 // Init: both off
    CHECK(fp && disp(q, P_DUCK) == "0%" && disp(q, P_PREDELAY_SYNC) == "Off", "a factory preset and Init turn Duck and SYNC off [%s]",
          disp(q, P_PREDELAY).c_str());
    wait_for([&] { return idle(q); }, 30);
    q->d(q, 1, 0, 0, nullptr, 0);
  }
  std::atomic<bool> run{true}, sane{true}; std::atomic<long> blocks{0};
  std::thread audio([&] {
    std::vector<float> l(128), ol(128), orr(128); long ph = 0;
    while (run) {
      for (int i = 0; i < 128; i++, ph++) l[i] = (float)(0.2 * std::sin(2 * M_PI * 110 * ph / 44100.0));
      float* in[2] = {l.data(), l.data()}; float* out[2] = {ol.data(), orr.data()};
      d->pr(d, in, out, 128);
      for (int i = 0; i < 128; i++) if (!std::isfinite(ol[i])) sane = false;
      blocks++;
      std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
  });
  for (int k = 0; k < 24; k++) {
    d->setP(d, k % 3 ? P_IR_NEXT : P_IR_PACK_NEXT, 1.0f);
    d->setP(d, P_LENGTH, (k % 4) / 4.0f + 0.2f);
    for (int j = 0; j < 12; j++) { d->setP(d, P_DECAY, ((k * 12 + j) * 7 % 11) / 10.0f); std::this_thread::sleep_for(std::chrono::milliseconds(3)); }   // Decay turned fast
    if (k % 8 == 0) d->setP(d, P_RESCAN, 1.0f);
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
  }
  wait_for([&] { return idle(d); });
  run = false; audio.join();
  CHECK(sane, "24 browses (a 7 s IR among them), Length and fast Decay changes and rescans during %ld audio blocks: output always finite", (long)blocks);
  auto t0 = std::chrono::steady_clock::now();
  d->d(d, 1, 0, 0, nullptr, 0); a->d(a, 1, 0, 0, nullptr, 0);
  double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  CHECK(ms < 2000, "instances close promptly (%.0f ms for two)", ms);
  { // MPC unloads the plugin, then exits (New Project restarts it): no exit handler may be left pointing into the plugin
    dlclose(h);
    void* still = dlopen(argv[1], RTLD_NOW | RTLD_NOLOAD);       // (g++ marks the PC build as never unloaded)
    fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) exit(0);
    int st = 0; waitpid(pid, &st, 0);
    CHECK(pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0, "a clean exit after the plugin is closed (%s, wait status 0x%x)",
          still ? "still loaded" : "unloaded", st);
  }
  fs::remove_all(m1, ec); fs::remove_all(m2, ec);
  printf("%s (%d failure%s)\n", fails ? "FAILED" : "PASSED", fails, fails == 1 ? "" : "s");
  fflush(stdout);                                               // (a handler left behind crashes this process too)
  return fails ? 1 : 0;
}
