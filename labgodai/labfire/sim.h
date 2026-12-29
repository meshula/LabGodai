#pragma once

// LabFire simulation compute core (t-fire-gas-advect, t-fire-vel-forces).
//
// Authored MSL kernels under labgodai/labfire/shaders/ (embedded at build
// time by the embed_msl.cmake build step) implement the reference
// kernels:
//   gas chain:      gas_forward (+ gas_correct when preset.mac) -> gas[1],
//                   then gas_sources gas[1] -> gas[0].
//   velocity chain: MAC: mac_advect -> mac_center -> vel_sources -> vel_curl
//                   -> vel_confine -> mac_to_faces -> mac_divergence ->
//                   vel_jacobi (N/2 pairs + final odd, ends prs[0]) ->
//                   mac_project -> mac_center final; colocada: vel_advect ->
//                   vel_sources -> vel_curl -> vel_confine ->
//                   vel_divergence -> vel_jacobi -> vel_project.
//
// Fields, sampler policies, SimParams packing and ping-pong index-0 endings
// follow docs/simulation-contract.md §4/§5.1/§6.1/§7. Self-tests in
// runSimSelfTests() seed small deterministic fields and verify transport,
// vorticity, buoyancy, body masks and finiteness.

#include "config.h"
#include "gpu.h"
#include "noise_lut.h"

#include <cstdint>
#include <string>
#include <vector>

namespace labfire {

// Body view consumed by the simulation kernels (reference FireSim.body).
struct SimBodyState {
    Vec3 min{-1.0f, -1.0f, -1.0f};
    Vec3 size{2.0f, 2.0f, 2.0f};
    float margin = 0.0f;
    float bounce = 0.0f;
    float fuel = 0.0f;
    float soot = 0.0f;
    float wrapGain = 1.0f;
    bool active = false;
};

struct SimSelfTestCase {
    std::string id;     // e.g. "sim.gas.mac"
    bool pass = false;
    std::string detail; // key=value diagnostics
};

struct SimSelfTestReport {
    bool ran = false;
    std::vector<SimSelfTestCase> cases;
};

// Divergence/Jacobi diagnostic hook (reference measure_divergence):
// RMS divergence on free interior cells before/after projection, RMS Jacobi
// residual of the final pressure, free cell count and iteration count.
struct SimDiagnostics {
    double divBefore = 0.0;
    double divAfter = 0.0;
    double jacobiResid = 0.0;
    int freeCells = 0;
    int iterations = 0;
    bool finite = false;
};

struct SimProbeData {
    SimDiagnostics diag;
    float gasMax = 0.0f;
    float gasMin = 0.0f;
    float sootMax = 0.0f;
    float velMax = 0.0f;
    float prsMax = 0.0f;
    float lightMax = 0.0f;
    float lightMean = 0.0f;
    float farMax = 0.0f;
    float farMean = 0.0f;
    float moonMin = 0.0f;
    float moonMax = 0.0f;
    uint64_t hash = 0;
    bool finite = false;
    bool valid = false;
};

struct SimAxisSample {
    float x = 0.0f;
    float temp = 0.0f;
    float speed = 0.0f;
    float soot = 0.0f;
};

struct SimBodyProbe {
    int inside = 0;
    int nearSurface = 0;
    int empty = 0;
    int burning = 0;
    float minSd = 0.0f;
    float maxSd = 0.0f;
    bool finite = false;
};

class FireSim {
public:
    FireSim();
    ~FireSim() = default;
    FireSim(const FireSim&) = delete;
    FireSim& operator=(const FireSim&) = delete;

    // Allocates the contract field set for cfg.preset.grid and compiles the
    // authored MSL kernels. Requires GpuContext compute availability and a
    // generated noise texture (NoiseLut::noise). Cleans up on failure.
    bool init(GpuContext& gpu, const Config& cfg, NoiseLut& noise,
              std::string* error = nullptr);
    void destroy(GpuContext& gpu);
    bool ready() const { return ready_; }
    bool computeReady() const { return ready_; }

    // One fixed simulation step (SIM_DT): packs SimParams with the current
    // simulation time, runs the gas advection chain and then the velocity/
    // force chain. No synchronous readback occurs here.
    bool step(const Config& cfg, std::string* error = nullptr);

    // Fire light passes (moon shadow, gather, diffuse x6 pairs, far x6 pairs).
    // Called once per frame that ran simulation steps (and per pre-roll step)
    // so near/far light and the far-light occupancy mask stay current.
    bool relight(const Config& cfg, std::string* error = nullptr);

    // SimParams block (17 vec4 = 272 bytes) for the given simulation time.
    SimBlock packParams(const Config& cfg, double time) const;

    // Field accessors (contract §4; result/readable fields are index 0).
    Field3D& gas(int i) { return gas_[i]; }
    Field3D& gasTmp() { return gasTmp_; }
    Field3D& vel(int i) { return vel_[i]; }
    Field3D& centered(int i) { return centered_[i]; }
    Field3D& prs(int i) { return prs_[i]; }
    Field3D& rhs() { return rhs_; }
    Field3D& curl() { return curl_; }
    Field3D& moon() { return moon_; }
    Field3D& light(int i) { return light_[i]; }
    Field3D& lightSrc() { return lightSrc_; }
    Field3D& lightFar(int i) { return lightFar_[i]; }
    Field3D& vis(int i) { return vis_[i]; }
    Field3D& bodyTex() { return bodyTex_; }
    const Field3D& gas(int i) const { return gas_[i]; }
    const Field3D& vel(int i) const { return vel_[i]; }
    const Field3D& centered(int i) const { return centered_[i]; }

    int grid(int axis) const { return grid_[axis]; }
    int halfGrid(int axis) const { return half_[axis]; }
    int quarterGrid(int axis) const { return quarter_[axis]; }
    int eighthGrid(int axis) const { return eighth_[axis]; }
    uint64_t frame() const { return frame_; }
    double simTime() const { return time_; }
    void resetClock() { frame_ = 0; time_ = 0.0; }
    void setFrame(uint64_t frame) { frame_ = frame; }

    // Body state packed into SimParams (Burnable integration fills this
    // later; tests use it for the mask/bounce scenarios).
    void setBodyState(const SimBodyState& body) { body_ = body; }
    const SimBodyState& bodyState() const { return body_; }
    // Dragon mouth/jet inputs (reference main.gd: sim.mouth = dragon.mouth_position;
    // sim.jet_dir = dragon.jet_direction). Defaults to worldConstants() until a
    // dragon/pose overrides them.
    void setMouthJet(const Vec3& mouth, const Vec3& jetDir) {
        mouthPos_ = mouth;
        jetDir_ = jetDir;
    }
    const Vec3& mouthPosition() const { return mouthPos_; }
    const Vec3& jetDirection() const { return jetDir_; }
    // Active Burnable obstacle override (rock_center / rock_radius / rock_smoke
    // in reference FireSim.apply_to_sim); disabled uses cfg/world defaults.
    void setBodyObstacle(const Vec3& center, float radius, float smoke) {
        bodyObstacleActive_ = true;
        bodyObstacleCenter_ = center;
        bodyObstacleRadius_ = radius;
        bodyObstacleSmoke_ = smoke;
    }
    void clearBodyObstacle() { bodyObstacleActive_ = false; }

    // Direct kernel pass helpers used by self-tests and downstream probes.
    // runGasPasses runs advection then gas_sources, leaving the result at
    // gas(0). runGasAdvectOnly runs only the advection passes and swaps the
    // result to gas(0) for isolated transport tests.
    bool runGasPasses(const Config& cfg, const SimBlock& params, bool macCormack,
                      bool faces, std::string* error = nullptr);
    bool runGasAdvectOnly(const Config& cfg, const SimBlock& params,
                          bool macCormack, bool faces,
                          std::string* error = nullptr);
    bool runGasSourcesPass(const Config& cfg, const SimBlock& params,
                           bool faces, std::string* error = nullptr);
    bool runVelocityPasses(const Config& cfg, const SimBlock& params,
                           std::string* error = nullptr);

    // Synchronous diagnostic readback (uses the diag_divergence SSBO pass).
    // Call only in probe/test or other allowed sync phases.
    bool measureDivergence(const Config& cfg, SimDiagnostics* out,
                           std::string* error = nullptr);
    // Probe helpers (reference measure_divergence/measure_axis/measure_body):
    // read gas/velocity/pressure/light fields and build the SIM/SIMAXIS/LIGHT
    // records. Readbacks are synchronous and allowed only in probe/still/test.
    bool measureProbe(const Config& cfg, SimProbeData* out,
                      std::string* error = nullptr);
    bool measureAxis(const Config& cfg, std::vector<SimAxisSample>* out,
                     std::string* error = nullptr);
    bool measureBody(SimBodyProbe* out, std::string* error = nullptr);

private:
    friend SimSelfTestReport runSimSelfTests(GpuContext& gpu, NoiseLut& noise);

    bool createField(GpuContext& gpu, Field3D& field, const char* name,
                     int w, int h, int d, GLenum format, bool linear,
                     bool repeat, std::string* error);
    bool createKernel(GpuContext& gpu, Kernel& kernel, const char* name,
                      const char* defines, const char* body,
                      int paramBytes,
                      const std::vector<BindingRequirement>& bindings,
                      std::string* error);
    bool runGasAdvectPasses(const Config& cfg, const SimBlock& params,
                            bool macCormack, bool faces, std::string* error);
    bool runJacobiIterations(const SimBlock& params, int iterations,
                             bool mac, std::string* error);

    bool ready_ = false;
    GpuContext* gpu_ = nullptr;
    NoiseLut* noise_ = nullptr;
    int grid_[3] = {0, 0, 0};
    int half_[3] = {0, 0, 0};
    int quarter_[3] = {0, 0, 0};
    int eighth_[3] = {0, 0, 0};
    uint64_t frame_ = 0;
    double time_ = 0.0;
    SimBodyState body_;
    Vec3 mouthPos_{kMouthPos};
    Vec3 jetDir_{0.969334f, -0.245747f, 0.0f};
    bool bodyObstacleActive_ = false;
    Vec3 bodyObstacleCenter_{};
    float bodyObstacleRadius_ = 0.0f;
    float bodyObstacleSmoke_ = 0.0f;
    Buffer diagBuf_;

    Field3D gas_[2];
    Field3D gasTmp_;
    Field3D vel_[3];
    Field3D centered_[3];
    Field3D prs_[2];
    Field3D rhs_;
    Field3D curl_;
    Field3D moon_;
    Field3D light_[2];
    Field3D lightSrc_;
    Field3D lightFar_[2];
    Field3D vis_[2];
    Field3D bodyTex_;

    Kernel kGasForwardCenter_;
    Kernel kGasCorrectCenter_;
    Kernel kGasForwardFaces_;
    Kernel kGasCorrectFaces_;
    Kernel kMacAdvect_;
    Kernel kMacCenter_;
    Kernel kMacToFaces_;
    Kernel kVelAdvect_;
    Kernel kVelSources_;
    Kernel kVelCurl_;
    Kernel kVelConfine_;
    Kernel kGasSourcesCenter_;
    Kernel kGasSourcesFaces_;
    Kernel kMacDivergence_;
    Kernel kVelDivergence_;
    Kernel kVelJacobiMac_;
    Kernel kVelJacobiCol_;
    Kernel kMacProject_;
    Kernel kVelProject_;
    Kernel kDiagDivergenceMac_;
    Kernel kDiagDivergenceCol_;
    Kernel kLightMoon_;
    Kernel kLightGather_;
    Kernel kLightDiffuse_;
    Kernel kLightFar_;
};

// Deterministic GPU self-tests (tiny 32x16x16 grid, isolated temp resources,
// all released before return). Covers gas MacCormack/plain/faces/occupancy/
// subgrid, gas sources (quiescent/jet/combustion/overrides/body), velocity
// constant advection, analytic curl, vorticity confinement, buoyant
// acceleration, body bounce/mask, pressure projection and finite multi-step.
SimSelfTestReport runSimSelfTests(GpuContext& gpu, NoiseLut& noise);

} // namespace labfire
