#include "prep.h"
#include <vitasdk.h>
#include <vita2d.h>
#include <algorithm>
#include <cstring>
#include <sstream>

// A separate executable gives conversion its memory back before Mono and the
// renderer start. Large textures need at most 64 MiB decoded + 16 MiB resized;
// audio is streamed in 4096-frame buffers.
extern "C" { int _newlib_heap_size_user = 128 * 1024 * 1024; }
#ifndef CV_PREP_ROOT
#define CV_PREP_ROOT "ux0:/data/Celeste"
#endif
namespace {
const std::string root = CV_PREP_ROOT;
vita2d_pgf* font = nullptr;
FILE* log_file = nullptr;
uint64_t last_draw = 0, last_log = 0, began = 0;
unsigned confirm = SCE_CTRL_CROSS;
const char* confirm_name = "Cross";
const unsigned white = RGBA8(241, 242, 252, 255), muted = RGBA8(171, 181, 207, 255), accent = RGBA8(168, 143, 255, 255);
void note(const std::string& text) {
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    if (log_file) { fprintf(log_file, "[%llu ms] %s\n", (unsigned long long)((sceKernelGetProcessTimeWide() - began) / 1000), text.c_str()); fflush(log_file); }
}
void text(int x, int y, float scale, unsigned color, const std::string& value) { vita2d_pgf_draw_text(font, x, y, color, scale, value.c_str()); }
void wrapped(const std::string& value, int y, unsigned color, unsigned maximum = 6) {
    std::istringstream input(value); std::string word, line; unsigned lines = 0;
    while (input >> word) {
        if (!line.empty() && vita2d_pgf_text_width(font, 1.0f, (line + " " + word).c_str()) > 836) {
            text(62, y, 1.0f, color, line); y += 29; line.clear(); if (++lines >= maximum) return;
        }
        line += (line.empty() ? "" : " ") + word;
    }
    if (!line.empty() && lines < maximum) text(62, y, 1.0f, color, line);
}
void capture_if_requested() {
    const auto marker = root + "/capture-setup.txt";
    if (!prep::exists(marker)) return;
    vita2d_wait_rendering_done();
    SceDisplayFrameBuf fb = {}; fb.size = sizeof(fb);
    if (sceDisplayGetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0 || !fb.base) return;
    try {
        uint32_t stride = (fb.width * 3 + 3) & ~3u;
        prep::Bytes header(54, 0); header[0] = 'B'; header[1] = 'M';
        prep::put32(header.data() + 2, 54 + stride * fb.height); prep::put32(header.data() + 10, 54);
        prep::put32(header.data() + 14, 40); prep::put32(header.data() + 18, fb.width); prep::put32(header.data() + 22, fb.height);
        prep::put16(header.data() + 26, 1); prep::put16(header.data() + 28, 24);
        prep::AtomicFile out(root + "/setup.bmp"); out.file->write(header.data(), header.size()); prep::Bytes row(stride, 0);
        for (int y = int(fb.height) - 1; y >= 0; --y) {
            auto* pixels = static_cast<const uint32_t*>(fb.base) + size_t(y) * fb.pitch;
            for (unsigned x = 0; x < fb.width; ++x) { row[x * 3] = pixels[x] >> 16; row[x * 3 + 1] = pixels[x] >> 8; row[x * 3 + 2] = pixels[x]; }
            out.file->write(row.data(), row.size());
        }
        out.commit(); remove(marker.c_str());
    } catch (const std::exception& e) { note(std::string("Screenshot: ") + e.what()); }
}
void draw(const prep::Status& status, bool stopped = false) {
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    vita2d_start_drawing(); vita2d_clear_screen();
    text(60, 75, 1.8f, white, "Celeste setup");
    text(62, 112, 0.9f, muted, "Prepare your game on the Vita. No computer conversion tools needed.");
    vita2d_draw_rectangle(62, 139, 836, 2, RGBA8(55, 66, 93, 255));
    text(62, 192, 1.25f, accent, status.phase);
    if (stopped) {
        wrapped(status.item, 238, white);
        text(62, 493, 0.95f, muted, std::string("Press ") + confirm_name + " to retry. Use the PS button to close setup.");
    } else {
        auto item = status.item;
        if (item.size() > 90) item = "..." + item.substr(item.size() - 87);
        wrapped(item, 238, white, 2);
        vita2d_draw_rectangle(62, 327, 836, 14, RGBA8(44, 54, 78, 255));
        if (status.total) {
            float fraction = float(std::min(status.current, status.total)) / float(status.total);
            vita2d_draw_rectangle(62, 327, 836 * fraction, 14, accent);
            text(62, 378, 1.0f, white, std::to_string(unsigned(fraction * 100)) + "% of this step");
        }
        if (status.files) text(640, 378, 0.9f, muted, std::to_string(status.file) + " of " + std::to_string(status.files));
        unsigned elapsed = unsigned((sceKernelGetProcessTimeWide() - began) / 1000000);
        text(62, 436, 0.9f, muted, "Elapsed: " + std::to_string(elapsed / 60) + " min " + std::to_string(elapsed % 60) + " sec");
        text(62, 493, 0.95f, muted, "Triangle: pause safely. Completed work is saved for next time.");
    }
    vita2d_end_drawing(); vita2d_swap_buffers(); capture_if_requested();
}
void progress(const prep::Status& status) {
    uint64_t now = sceKernelGetProcessTimeWide();
    if (now - last_log >= 5000000 || status.phase == "Ready to play") {
        note(status.phase + " | " + status.item + " | " + std::to_string(status.current) + "/" + std::to_string(status.total)
             + " | " + std::to_string(status.file) + "/" + std::to_string(status.files)); last_log = now;
    }
    if (now - last_draw < 100000 && status.phase != "Ready to play") return;
#ifdef CV_PREP_TEST
    // Pause with an original bank's temporary copy still open.
    if (status.phase == "Copying" && status.item == "Content/FMOD/Desktop/music.bank" &&
            status.current > 0 && prep::exists(root + "/pause-original-test.txt")) {
        remove((root + "/pause-original-test.txt").c_str());
        throw prep::Paused();
    }
    // Exercise the same exception/unwind path as Triangle at a repeatable
    // point, after planning and while a texture's temporary output is open.
    if (status.phase == "Preparing textures" && prep::exists(root + "/pause-test.txt")) {
        remove((root + "/pause-test.txt").c_str()); throw prep::Paused();
    }
#endif
    SceCtrlData pad = {}; sceCtrlPeekBufferPositive(0, &pad, 1);
    if (pad.buttons & SCE_CTRL_TRIANGLE) throw prep::Paused();
    draw(status); last_draw = now;
}
void wait_retry(const std::string& title, const std::string& message) {
    unsigned previous = ~0u;
    for (;;) {
        draw({title, message}, true);
        SceCtrlData pad = {}; sceCtrlPeekBufferPositive(0, &pad, 1);
        if ((pad.buttons & confirm) && !(previous & confirm)) return;
        previous = pad.buttons; sceKernelDelayThread(50000);
    }
}
}
int main() {
    began = sceKernelGetProcessTimeWide();
    scePowerSetArmClockFrequency(444); scePowerSetBusClockFrequency(222); scePowerSetGpuClockFrequency(222);
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    int assign = 1;
    if (sceRegMgrGetKeyInt("/CONFIG/SYSTEM", "button_assign", &assign) == 0 && assign == 0) { confirm = SCE_CTRL_CIRCLE; confirm_name = "Circle"; }
    if (vita2d_init() <= 0) { sceKernelExitProcess(1); return 1; }
    vita2d_set_clear_color(RGBA8(17, 23, 40, 255)); vita2d_set_vblank_wait(1);
    font = vita2d_load_default_pgf();
    if (!font) { vita2d_fini(); sceKernelExitProcess(1); return 1; }
    try {
        prep::directories(root + "/.assetprep"); prep::directories(root + "/source");
        log_file = fopen((root + "/.assetprep/setup.log").c_str(), "a"); note("SETUP STARTED");
        for (;;) {
            try {
                if (!prep::exists(root + "/source/Celeste.exe")) {
                    wait_retry("Copy your game files", "Copy Celeste.exe, FNA.dll, gamecontrollerdb.txt and the complete Content folder from your original Celeste 1.4.0.0 installation into " + root + "/source/. Then retry setup.");
                    continue;
                }
                prep::Options options;
                options.source = root + "/source";
                options.destination = root;
                options.progress = progress;
                options.trace = note;
#ifdef CV_VENEZIA_AUDIO
                prep::require(prep::exists(root + "/fmod/libfmodstudio.suprx"),
                    "Copy your supported Vita FMOD library into the game's fmod folder before setup.");
#endif
                options.free_space = []() {
                    SceIoDevInfo info = {};
                    prep::require(sceIoDevctl("ux0:", 0x3001, nullptr, 0, &info, sizeof(info)) >= 0 && info.free_size >= 0, "Cannot check free space on the memory card.");
                    return uint64_t(info.free_size);
                };
                options.sync_storage = []() { prep::require(sceIoSync("ux0:", 0) >= 0, "Could not finish writing to the memory card. Resume setup to retry."); };
                prep::run(options); note("SETUP COMPLETE");
                if (log_file) { fclose(log_file); log_file = nullptr; }
#ifdef CV_PREP_TEST
                if (!prep::exists(root + "/handoff-test.txt")) {
                    for (;;) {
                        draw({"Setup test complete", "Prepared files were kept in the isolated test folder.", 1, 1});
                        sceKernelDelayThread(100000);
                    }
                }
#endif
                sceKernelDelayThread(1000000);
                vita2d_wait_rendering_done(); vita2d_free_pgf(font); font = nullptr; vita2d_fini();
#ifdef CV_PREP_TEST
                int rc = sceAppMgrLoadExec("app0:celeste-game-check.self", nullptr, nullptr);
#else
                int rc = sceAppMgrLoadExec("app0:eboot.bin", nullptr, nullptr);
#endif
                // If handoff is refused, the next normal launch still sees the
                // completed install. Record the code and exit instead of looping.
                FILE* f = fopen((root + "/.assetprep/setup.log").c_str(), "a");
                if (f) { fprintf(f, "Game handoff failed: %08x\n", unsigned(rc)); fclose(f); }
                sceKernelExitProcess(rc < 0 ? 1 : 0); return rc < 0 ? 1 : 0;
            } catch (const prep::Paused& e) { note(e.what()); wait_retry("Setup paused", e.what()); }
              catch (const std::exception& e) { note(std::string("ERROR: ") + e.what()); wait_retry("Setup needs attention", e.what()); }
        }
    } catch (const std::exception& e) { wait_retry("Setup needs attention", e.what()); }
    sceKernelExitProcess(1); return 1;
}
