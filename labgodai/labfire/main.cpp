// LabFire showcase entry (t-fire-scaffold).
//
// Custom main: parses CLI before window creation (--help exits 0 without a
// window), runs showcase_host callbacks through App, and returns the app exit
// code after labgl_showcase_run (host loop itself returns 0 after s.stop):
//   0 success / --help / probes passed
//   1 init/asset/shader/write failure
//   2 hard --probe failure
// See docs/architecture.md and docs/verification-plan.md.

#include "app.h"

#include <cstdio>
#include <string>

namespace {

labfire::App g_app;

bool cb_init(LabglShowcase& s) { return g_app.onInit(s); }
void cb_event(LabglShowcase& s, const RGFW_event& ev) { g_app.onEvent(s, ev); }
void cb_frame(LabglShowcase& s, float dt) { g_app.onFrame(s, dt); }
void cb_resize(LabglShowcase& s) { g_app.onResize(s); }
void cb_shutdown(LabglShowcase& s) { g_app.onShutdown(s); }

} // namespace

int main(int argc, char** argv)
{
    labfire::Options opts;
    std::string err;
    const labfire::ParseStatus st = labfire::parseCli(argc, argv, opts, err);
    if (st == labfire::ParseStatus::Help) {
        labfire::printUsage(stdout, argc > 0 ? argv[0] : "labfire_demo");
        return 0;
    }
    if (st == labfire::ParseStatus::Error) {
        std::fprintf(stderr, "LabFire: %s\n", err.c_str());
        return 1;
    }
    labfire::Config cfg;
    cfg.build(opts);
    g_app.configure(cfg);

    LabglShowcase s{};
    s.title = "LabFire — Project Dracarys (LabGL Metal)";
    s.width = opts.windowWidth > 0 ? opts.windowWidth : 1600;
    s.height = opts.windowHeight > 0 ? opts.windowHeight : 900;
    // Re-query pixel size each frame so a DPI change without a window resize
    // reaches onResize (showcase_host keeps the last good size on failure).
    s.pollSize = true;
    s.init = cb_init;
    s.event = cb_event;
    s.frame = cb_frame;
    s.resize = cb_resize;
    s.shutdown = cb_shutdown;
    if (opts.fullscreen) s.windowFlags |= RGFW_windowFullscreen;
    // manageFrame = true (default): host calls labgl_beginFrame/labgl_present.
    // setExitKey = true (default): Esc closes the window.

    const int hostRc = labgl_showcase_run(s, argc, argv);
    if (hostRc != 0) return hostRc;
    return g_app.exitCode();
}
