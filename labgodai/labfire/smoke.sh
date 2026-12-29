#!/bin/sh
# LabFire scaffold smoke test (t-fire-scaffold).
# Builds the Metal target, verifies the copied asset manifest, runs --help,
# --probe (asset checks + core texture uploads), deterministic --still twice
# and a short --profile/--quit-after interactive launch. Also exercises the
# missing-required-asset failure path against the build-tree mirror.
set -eu

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
LABFIRE_DIR=${LABFIRE_DIR:-$(CDPATH= cd -- "$HERE/../.." && pwd)}
LABGL_DIR=${LABGL_DIR:-$(CDPATH= cd -- "$LABFIRE_DIR/../LabGL" && pwd)}
BUILD_DIR=${BUILD_DIR:-"$LABFIRE_DIR/build-opt"}
BIN="$BUILD_DIR/labgodai/labfire_demo"
BUILD_ASSETS="$BUILD_DIR/assets/labfire"

echo "== build $BIN =="
cmake --build "$BUILD_DIR" --target labfire_demo -j

TMP=$(mktemp -d "${TMPDIR:-/tmp}/labfire_smoke.XXXXXX")
IMG_CMP="$HERE/image_compare.py"
# Tolerance comparison for stills: two processes may drift by a few GPU LSBs
# (auto-exposure/rough-surface epsilon; see docs/dragon.md). Thresholds:
# PSNR >= 48 dB, <= 1% pixels differing, max channel diff <= 128.
same_image() {
    python3 "$IMG_CMP" "$1" "$2" >/dev/null 2>&1
}
BACKUP="$TMP/rock.png"
MISSING="$BUILD_ASSETS/textures/rock.png"
HIDDEN="$TMP/rock.hidden"
restore() {
    if [ -f "$HIDDEN" ] && [ ! -f "$MISSING" ]; then
        mv "$HIDDEN" "$MISSING"
    fi
    rm -rf "$TMP"
}
trap restore EXIT INT TERM

echo "== sha256 manifest =="
(cd "$LABFIRE_DIR/assets/labfire" && shasum -a 256 -c SHA256SUMS >/dev/null)
echo "manifest OK"

echo "== --help =="
"$BIN" --help >"$TMP/help.txt"
grep -q -- "--still=<path>" "$TMP/help.txt"
grep -q -- "--lang=pt|en|es" "$TMP/help.txt"
echo "help OK"

echo "== --probe (assets) =="
"$BIN" --probe --time=0 >"$TMP/probe.txt" 2>"$TMP/probe.err"
grep -q 'PROBE PASS check=assets.manifest .*missing_core=0' "$TMP/probe.txt"
grep -q 'PROBE PASS check=assets.sha256 checked=32' "$TMP/probe.txt"
grep -q 'PROBE PASS check=assets.models checked=4' "$TMP/probe.txt"
grep -q 'PROBE PASS check=assets.upload_core uploaded=15' "$TMP/probe.txt"
grep -q '^DATA block_sizes sim=272 volume=208 instances=1040 body=1728 waves=3344$' "$TMP/probe.txt"
grep -q 'PROBE PASS check=data.blocks sim=272 volume=208 instances=1040 body=1728 waves=3344' "$TMP/probe.txt"
grep -q 'PROBE PASS check=gpu.fields ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=gpu.formats ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=gpu.bindings ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=gpu.readback ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=gpu.pingpong ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=gpu.compile_diag ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=gpu.teardown ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=ui.metrics ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=ui.slider ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=ui.widgets ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=ui.view_state ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=ui.input ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=ui.claims ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=ui.sample_layout ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=ui.sample_panel ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=ui.sample_drag ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=tunables.model sections=5 rows=44 ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=tunables.panel ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=tunables.drag ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=tunables.seam ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=tunables.state ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=ui.tunables sections=5 rows=44 visible=0 open=0 hud=1 folded0=1 scroll=0.0 active=-1:-1 live=1' "$TMP/probe.txt"
grep -q 'PROBE PASS check=hud.chips ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=hud.layers ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=hud.layout ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=hud.parts ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=hud.format ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=hud.claims ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=ui.hud visible=1 preset=high grid=256x128x128 voxels=4.2 fps=60 sim_hz=60 firing=0 target=ROCHA parts=0 done=0 alpha=0.0 boot=0 chips=7 panel=0' "$TMP/probe.txt"
grep -q 'PROBE PASS check=ui.font ' "$TMP/probe.txt"
grep -q '^CONFIG preset=high grid=256x128x128 cells=4194304 steps=96 jacobi=20 mac=1 solver=mac embers=24000 shadow=2048 tonemap=agx gi=2.2 ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=config.preset ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=config.presets ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=config.world ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=config.tunables ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=config.cli ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=config.cli_bad ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=config.clock ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=config.firing .* manual_space=1' "$TMP/probe.txt"
grep -q 'PROBE PASS check=input.script ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=input.routing .*keys_ok=1 mouse_ok=1' "$TMP/probe.txt"
grep -q 'PROBE PASS check=config.preset_switch ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=config.tunables_live ' "$TMP/probe.txt"
grep -Eq '^DATA noise_hash=[0-9a-f]{16} min=.* max=.* mean=.* nonconst=1$' "$TMP/probe.txt"
grep -Eq '^DATA lut_hash=[0-9a-f]{16} size=256 t0=\(0\.0000,0\.0000,0\.0000\) t05=.* t1=.* t15=.* t2=.* alpha1=1$' "$TMP/probe.txt"
grep -q 'PROBE PASS check=data.noise ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=data.lut ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=data.bind_smoke noise_repeat_wrap=1 lut_t1=1 lut_t2=1' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.gas.mac ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.gas.plain ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.gas.faces ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.gas.mask ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.gas.subgrid ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.gas.sources.quiescent ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.gas.sources.jet ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.gas.sources.combust ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.gas.sources.combust_burndown ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.gas.sources.overrides ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.gas.sources.body ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.gas.sources.mouth ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.pressure.mac ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.pressure.colocada ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.light ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.probe.body ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.vel.advect ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.vel.curl ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.vel.confine ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.vel.buoyancy ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.vel.colocada ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.vel.body ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=sim.vel.finite ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=scene.camera ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=scene.shader ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=scene.target color=RGBA16F depth=DEPTH24 .*max_hdr=' "$TMP/probe.txt"
grep -q 'PROBE PASS check=scene.depth expected=.* sampled=.* err=.* bg=1\.0000 ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=scene.depth_readback ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=scene.present hdr=' "$TMP/probe.txt"
grep -q 'PROBE PASS check=scene.main width=.* height=.* drawable_match=1' "$TMP/probe.txt"
grep -q 'PROBE PASS check=volume.targets volume=.* expected=.* composite=RGBA16F' "$TMP/probe.txt"
grep -q 'PROBE PASS check=volume.instances max_instances=16 default_n=1 ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=volume.march mode=empty ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=volume.resolve history=0 frame=1 ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=volume.preview composite=RGBA16F ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=volume.copy size=16x16 ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=volume.resolve.unit size=8x8 ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=post.chain programs=.* tonemap=RGBA8 ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.mesh.rock target=rocha verts=20252 raw_verts=20252 sim_tris=40500 .*parts=1 listed=1 closed=1 contacts=0 .*normal_align=0.874 ' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.mesh.tora target=tora verts=11218 raw_verts=12000 sim_tris=22432 .*closed=1 .*' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.mesh.escudo target=escudo verts=18172 raw_verts=20673 sim_tris=36340 .*closed=1 .*' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.mesh.boneco target=boneco verts=10314 raw_verts=10314 sim_tris=20560 .*parts=15 listed=14 closed=1 contacts=4727 pairs=938 rotatable=1 pad=0.30 .*' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.mesh.tocha target=tocha_ponta verts=4320 raw_verts=4867 sim_tris=8636 .*pad=0.10 .*' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.contract body_block=1728 tex_w=256 max_parts=24 nb_stride=12 nb_max=10 contact_dist=0.035 vol_res=64 refresh_every=3 jfa=32,16,8,4,2,1,1 cadence_hits=3 rt=fallback_no_ray_path' "$TMP/probe.txt"
grep -q '^BODY target=rocha t=0.000 vertices=20252 parts=1 melted=0.0000 avg_heat=0.0000 peak_heat=0.0000 peak_c=20 burning=0.0000 smoke=0.0000 glow=0.0000 done=0 finite=1 body_inside=55244 body_near=15525 body_empty=0 body_min=-1.0928 body_max=1.8877$' "$TMP/probe.txt"
grep -q '^PART target=rocha index=0 label="rocha" celsius=20 max_c=20 state=0 state_name="frio" burning=0.0000 hit=0 fire_c=20 fire_max_c=20 jet=0.0000 touch=0.0000$' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.resources target=rocha .*parts_tex=RGBA32F 24x1 stats_ring=1 parts_ring=1 ready=1' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.startup target=rocha vertices=20252 parts=1 labels_ok=1 material_ok=1 look=0 hud_celsius=1380 .* finite=1 done=0' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.state target=rocha melted=0.0000 avg_heat=0.0000 peak_heat=0.0000 peak_c=20 .* smoke=0.0000 glow=0.0000 done=0 finite=1 failed=0' "$TMP/probe.txt"
grep -q 'PROBE SKIP check=body.heat reason=no_fire' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.pose target=rocha yaw_deg=0.00 vertices=20252 max_err=0' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.field target=rocha dim=64 inside=55244 near=15525 empty=0 burning=0 min=-1.093 max=1.888 max_heat=0 max_burn=0 finite=1 done=0 hash=dd3fa367825bd88b' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.refresh target=rocha initial=dd3fa367825bd88b first=dd3fa367825bd88b second=dd3fa367825bd88b repeat_identical=1 .*' "$TMP/probe.txt"
grep -q 'PROBE SKIP check=body.rotate reason=not_rotatable' "$TMP/probe.txt"
grep -q 'PROBE PASS check=body.reset target=rocha cold=1 yaw_deg=0.00 yaw_kept=1 seed=3.70->15.01 seed_ok=1 geo_changed=1 field_inside=56321 .* finite=1' "$TMP/probe.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/probe.txt"
echo "probe OK"

echo "== deterministic noise/LUT repeat =="
"$BIN" --probe --time=0 >"$TMP/probe2.txt" 2>"$TMP/probe2.err"
HAVE_NOISE=$(sed -n 's/^\(DATA noise_hash=.*\)$/\1/p' "$TMP/probe.txt")
HAVE_NOISE2=$(sed -n 's/^\(DATA noise_hash=.*\)$/\1/p' "$TMP/probe2.txt")
[ -n "$HAVE_NOISE" ] && [ "$HAVE_NOISE" = "$HAVE_NOISE2" ]
HAVE_LUT=$(sed -n 's/^\(DATA lut_hash=.*\)$/\1/p' "$TMP/probe.txt")
HAVE_LUT2=$(sed -n 's/^\(DATA lut_hash=.*\)$/\1/p' "$TMP/probe2.txt")
[ -n "$HAVE_LUT" ] && [ "$HAVE_LUT" = "$HAVE_LUT2" ]
grep -E '^(DATA|PROBE)' "$TMP/probe.txt" >"$TMP/p1.txt"
grep -E '^(DATA|PROBE)' "$TMP/probe2.txt" >"$TMP/p2.txt"
diff "$TMP/p1.txt" "$TMP/p2.txt" >/dev/null
echo "noise/LUT repeat OK ($HAVE_NOISE ; $HAVE_LUT)"

echo "== config CLI precedence / preset resolution / firing schedule =="
"$BIN" --probe --q=inferno --steps=24 --jacobi=41 --maccormack=0 --lens=0 \
    --tonemap=aces --gi=3.5 --look=fire_on_smoke=3 --set=jet_speed=20 \
    --no-rock --time=2 --autofire=0 --fire-for=3 >"$TMP/cfg_ok.txt" 2>"$TMP/cfg_ok.err"
grep -q '^CONFIG preset=inferno grid=384x192x192 cells=14155776 steps=24 jacobi=40 mac=0 solver=mac embers=80000 shadow=4096 tonemap=aces gi=3.5 time=2.000 pre_roll_steps=120 ' "$TMP/cfg_ok.txt"
grep -q 'PROBE PASS check=config.preset preset=inferno ' "$TMP/cfg_ok.txt"
grep -q '^SIM t=2.000 steps=120 grid=384x192x192 ' "$TMP/cfg_ok.txt"
grep -q '^SIMAXIS samples=25 ' "$TMP/cfg_ok.txt"
grep -q '^LIGHT light_max=' "$TMP/cfg_ok.txt"
grep -q 'PROBE PASS check=sim.divergence ' "$TMP/cfg_ok.txt"
grep -q 'PROBE PASS check=sim.fields ' "$TMP/cfg_ok.txt"
grep -q 'PROBE PASS check=sim.axis ' "$TMP/cfg_ok.txt"
grep -q 'PROBE PASS check=light.active ' "$TMP/cfg_ok.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/cfg_ok.txt"
"$BIN" --probe --q=low --time=3 --autofire=0 --fire-for=3 --no-sim --no-dragon --no-rock --no-embers --no-volume >"$TMP/nosim.txt" 2>"$TMP/nosim.err"
grep -q 'PROBE PASS check=sim.no_sim .*inert=1' "$TMP/nosim.txt"
grep -q 'PROBE PASS check=light.no_sim .*inert=1' "$TMP/nosim.txt"
grep -q 'PROBE SKIP check=sim.divergence reason=disabled' "$TMP/nosim.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/nosim.txt"
"$BIN" --probe --q=nonexistent --steps=1 --look=bogus=1,fire_on_smoke=notnum \
    --set=bogus=1 --still >"$TMP/cfg_bad.txt" 2>"$TMP/cfg_bad.err"
grep -q '^CONFIG preset=high .* steps=4 ' "$TMP/cfg_bad.txt"
grep -q "unknown preset 'nonexistent' (using high)" "$TMP/cfg_bad.err"
grep -q -- '--steps=1 clamped to 4' "$TMP/cfg_bad.err"
grep -q -- "--look: unknown parameter 'bogus=1'" "$TMP/cfg_bad.err"
grep -q -- "--look: malformed entry 'fire_on_smoke=notnum'" "$TMP/cfg_bad.err"
grep -q -- "--set: unknown parameter 'bogus=1'" "$TMP/cfg_bad.err"
grep -q -- '--still needs a path; ignored' "$TMP/cfg_bad.err"
"$BIN" --still="$TMP/cfg_fire_a.png" --time=2 --autofire=0 --fire-for=3 >"$TMP/cfg_fire_a.log" 2>/dev/null
grep -q 'sim_t=2.000 frame=120 .* firing=1 ' "$TMP/cfg_fire_a.log"
"$BIN" --still="$TMP/cfg_fire_b.png" --time=2 --autofire=0 --fire-for=2 >"$TMP/cfg_fire_b.log" 2>/dev/null
grep -q 'sim_t=2.000 frame=120 .* firing=0 ' "$TMP/cfg_fire_b.log"
rm -f "$TMP/cfg_fire_a.png" "$TMP/cfg_fire_b.png"
echo "config CLI OK"

echo "== deterministic --still =="
"$BIN" --q=high --time=2 --autofire=0 --fire-for=3 --still="$TMP/a.png" >"$TMP/a.log" 2>"$TMP/a.err"
"$BIN" --q=high --time=2 --autofire=0 --fire-for=3 --still="$TMP/b.png" >"$TMP/b.log" 2>"$TMP/b.err"
grep -q '^SHOT path=' "$TMP/a.log"
grep -q '^SHOT path=' "$TMP/b.log"
HA=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/a.log")
HB=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/b.log")
[ -n "$HA" ] && [ -n "$HB" ] && same_image "$TMP/a.png" "$TMP/b.png"
rm -f "$TMP/a.png" "$TMP/b.png"
echo "still deterministic OK ($HA)"

echo "== scene pipeline: HDR target / depth / present / resize =="
"$BIN" --hud=0 --time=0 --still="$TMP/scene_a.png" >"$TMP/scene_a.log" 2>"$TMP/scene_a.err"
"$BIN" --hud=0 --time=0 --still="$TMP/scene_b.png" >"$TMP/scene_b.log" 2>"$TMP/scene_b.err"
grep -q '^SHOT path=' "$TMP/scene_a.log"
SA=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/scene_a.log")
SB=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/scene_b.log")
[ -n "$SA" ] && [ -n "$SB" ] && same_image "$TMP/scene_a.png" "$TMP/scene_b.png"
"$BIN" --window=1024x768 --probe --time=0 >"$TMP/scene_win_probe.txt" 2>"$TMP/scene_win_probe.err"
grep -q 'PROBE PASS check=scene.main width=.* height=.* drawable_match=1' "$TMP/scene_win_probe.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/scene_win_probe.txt"
PW=$(sed -n 's/^PROBE PASS check=scene.main width=\([0-9]*\) height=\([0-9]*\).*/\1/p' "$TMP/scene_win_probe.txt")
PH=$(sed -n 's/^PROBE PASS check=scene.main width=\([0-9]*\) height=\([0-9]*\).*/\2/p' "$TMP/scene_win_probe.txt")
"$BIN" --window=1024x768 --time=0 --hud=0 --still="$TMP/scene_win.png" >"$TMP/scene_win.log" 2>"$TMP/scene_win.err"
grep -q "^SHOT .* w=$PW h=$PH " "$TMP/scene_win.log"
rm -f "$TMP/scene_a.png" "$TMP/scene_b.png" "$TMP/scene_win.png"
echo "scene pipeline OK (scene still $SA, resized ${PW}x${PH})"

echo "== volume pipeline (march/resolve/scene copy/preview, toggles) =="
"$BIN" --q=low --time=1 --autofire=0 --fire-for=1 --hud=0 --still="$TMP/vol_a.png" >"$TMP/vol_a.log" 2>"$TMP/vol_a.err"
"$BIN" --q=low --time=1 --autofire=0 --fire-for=1 --hud=0 --still="$TMP/vol_b.png" >"$TMP/vol_b.log" 2>"$TMP/vol_b.err"
grep -q '^SHOT path=' "$TMP/vol_a.log"
VA=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/vol_a.log")
VB=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/vol_b.log")
[ -n "$VA" ] && [ -n "$VB" ] && same_image "$TMP/vol_a.png" "$TMP/vol_b.png"
"$BIN" --q=low --time=1 --autofire=0 --fire-for=1 --hud=0 --no-volume --still="$TMP/vol_off.png" >"$TMP/vol_off.log" 2>/dev/null
VOFF=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/vol_off.log")
[ -n "$VOFF" ] && [ "$VOFF" != "$VA" ]
"$BIN" --q=low --time=1 --autofire=0 --fire-for=1 --hud=0 --steps=24 --still="$TMP/vol_steps.png" >"$TMP/vol_steps.log" 2>/dev/null
VST=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/vol_steps.log")
[ -n "$VST" ] && [ "$VST" != "$VA" ]
"$BIN" --q=low --time=1 --autofire=0 --fire-for=1 --hud=0 --look=emit_gain=0.5,flame_body=1.5 --still="$TMP/vol_look.png" >"$TMP/vol_look.log" 2>/dev/null
VLK=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/vol_look.log")
[ -n "$VLK" ] && [ "$VLK" != "$VA" ]
rm -f "$TMP/vol_a.png" "$TMP/vol_b.png" "$TMP/vol_off.png" "$TMP/vol_steps.png" "$TMP/vol_look.png"
echo "volume pipeline OK (active $VA, no-volume $VOFF, steps24 $VST, look $VLK)"

echo "== burnable target meshes + body field (dummy rotation) =="
"$BIN" --q=low --alvo=boneco --time=0 --probe >"$TMP/body_boneco.txt" 2>"$TMP/body_boneco.err"
grep -q '^BODY target=boneco t=0.000 vertices=10314 parts=14 melted=0.0000 avg_heat=0.0000 peak_heat=0.0000 peak_c=20 .* done=0 finite=1 body_inside=2782 .*' "$TMP/body_boneco.txt"
grep -q '^PART target=boneco index=1 label="cabeça" celsius=20 max_c=20 state=0 state_name="frio" .*' "$TMP/body_boneco.txt"
grep -q '^PART target=boneco index=13 label="escudo (madeira)" celsius=20 .*' "$TMP/body_boneco.txt"
grep -q '^PART target=boneco index=14 label="escudo (ferro)" celsius=20 .*' "$TMP/body_boneco.txt"
grep -q 'PROBE PASS check=body.mesh.boneco target=boneco verts=10314 .*closed=1 contacts=4727 .*rotatable=1 pad=0.30 .*' "$TMP/body_boneco.txt"
grep -q 'PROBE PASS check=body.resources target=boneco .*parts_tex=RGBA32F 24x1 .* ready=1' "$TMP/body_boneco.txt"
grep -q 'PROBE PASS check=body.startup target=boneco vertices=10314 parts=14 labels_ok=1 material_ok=1 look=3 hud_celsius=1600 .* finite=1 done=0' "$TMP/body_boneco.txt"
grep -q 'PROBE PASS check=body.pose target=boneco yaw_deg=0.00 vertices=10314 max_err=0' "$TMP/body_boneco.txt"
grep -q 'PROBE PASS check=body.field target=boneco dim=64 inside=2782 near=14161 empty=0 burning=0 min=-0.1136 max=1.567 max_heat=0 max_burn=0 finite=1 done=0 hash=35ea4e52397172f8' "$TMP/body_boneco.txt"
grep -q 'PROBE PASS check=body.refresh target=boneco initial=35ea4e52397172f8 first=35ea4e52397172f8 second=35ea4e52397172f8 repeat_identical=1 ' "$TMP/body_boneco.txt"
grep -q 'PROBE PASS check=body.rotate target=boneco yaw_test_deg=90.0 hash0=35ea4e52397172f8 hash_rot=e4c3c8c59a660537 changed=1 pose_err=0 restored=1' "$TMP/body_boneco.txt"
grep -q 'PROBE PASS check=body.reset target=boneco cold=1 yaw_deg=0.00 yaw_kept=1 seed=3.70->3.70 seed_ok=1 geo_changed=0 field_inside=2782 field_hash=35ea4e52397172f8 finite=1' "$TMP/body_boneco.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/body_boneco.txt"
"$BIN" --q=low --alvo=boneco --giro=90 --time=0 --probe >"$TMP/body_giro.txt" 2>"$TMP/body_giro.err"
grep -q 'PROBE PASS check=body.pose target=boneco yaw_deg=90.00 vertices=10314 max_err=0' "$TMP/body_giro.txt"
grep -q 'PROBE PASS check=body.field target=boneco dim=64 inside=2782 near=14161 .* hash=e4c3c8c59a660537' "$TMP/body_giro.txt"
grep -q 'PROBE PASS check=body.rotate target=boneco yaw_test_deg=180.0 hash0=e4c3c8c59a660537 hash_rot=7a25f5bc057de139 changed=1 pose_err=0 restored=1' "$TMP/body_giro.txt"
grep -q 'PROBE PASS check=body.reset target=boneco cold=1 yaw_deg=90.00 yaw_kept=1 .*field_inside=2782 field_hash=e4c3c8c59a660537 finite=1' "$TMP/body_giro.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/body_giro.txt"
"$BIN" --q=low --alvo=boneco --time=2 --autofire=0 --fire-for=2 --probe --eventos >"$TMP/body_events.txt" 2>"$TMP/body_events.err"
grep -q 'PROBE PASS check=body.heat target=boneco melted=0.0001 avg_heat=0.0826 peak_heat=0.3197 peak_c=532 peak_cap=1.05 burning=0.0769 hit_parts=13 part_c=30..240 states_ok=1 events=33 events_ok=1 finite=1 done=0' "$TMP/body_events.txt"
grep -q '^EVENTO 0.367 fogo atingiu escudo (madeira): gás 1507 °C, jato 0.10, pele no fogo 47%, parte a 21 °C$' "$TMP/body_events.txt"
grep -q '^EVENTO 0.400 fogo atingiu cabeça: gás 768 °C, jato 0.03, pele no fogo 17%, parte a 20 °C$' "$TMP/body_events.txt"
grep -q '^EVENTO 1.600 o escudo está pelando: o boneco largaria o escudo aqui$' "$TMP/body_events.txt"
grep -q '^EVENTO 1.667 escudo (madeira): muito quente → em chamas (183 °C)$' "$TMP/body_events.txt"
grep -q '^EVENTO 1.667 o escudo pegou fogo$' "$TMP/body_events.txt"
EVN=$(grep -c '^EVENTO ' "$TMP/body_events.txt")
[ "$EVN" -eq 33 ]
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/body_events.txt"
"$BIN" --q=low --alvo=boneco --time=2 --autofire=0 --fire-for=2 --probe --eventos >"$TMP/body_events2.txt" 2>/dev/null
grep -E '^(BODY|PART|EVENTO|PROBE)' "$TMP/body_events.txt" >"$TMP/be1.txt"
grep -E '^(BODY|PART|EVENTO|PROBE)' "$TMP/body_events2.txt" >"$TMP/be2.txt"
diff "$TMP/be1.txt" "$TMP/be2.txt" >/dev/null
echo "burnable body OK (boneco verts=10314 contacts=4727 field 35ea4e52397172f8; giro=90 pose ok; t2 heat/events deterministic 33 incl BonecoFireReceiver)"

echo "== burnable targets (prefabs, lazy cache/switch/reset/rotation, receiver) =="
grep -q 'PROBE PASS check=targets.prefabs targets=4 order=rocha,tora,escudo,boneco node=Boneco rotatable=boneco pads=0.5,0.5,0.5,0.3 materials=rocha,tora,escudo,boneco shields=madeira(1),ferro(2) rock_override=center(2.4,1.2,0) radius=1.35 reset_seed=+11.31' "$TMP/probe.txt"
grep -q 'PROBE PASS check=targets.lifecycle order=rocha,tora,escudo,boneco,rocha loaded=4 cached=1 reset_boneco=1 reset_rock=1 rock_seed=15.01->26.32 geo_changed=1 spin_deg=9.00 field_restored=1 auto_spin=1 nonrot_noop=1' "$TMP/probe.txt"
grep -q 'PROBE PASS check=targets.hud targets=4 titles=ROCHA,TORA,ESCUDO,BONECO parts=1,1,1,14 melt_pct=0.0 peak_c=20 hud_ok=1' "$TMP/probe.txt"
grep -q 'PROBE PASS check=targets.receiver lines=5 hit_jet=1 shield_scorch=1 shield_ignited=1 damage_down=1 health_head=0 restore=1 health_after=100' "$TMP/probe.txt"
"$BIN" --q=low --alvo=tora --time=0 --probe --no-volume >"$TMP/tg_tora.txt" 2>/dev/null
grep -q 'PROBE PASS check=targets.lifecycle order=tora,escudo,boneco,rocha,tora loaded=4 cached=1 ' "$TMP/tg_tora.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/tg_tora.txt"
"$BIN" --q=low --alvo=escudo --time=0 --probe --no-volume >"$TMP/tg_esc.txt" 2>/dev/null
grep -q 'PROBE PASS check=targets.lifecycle order=escudo,boneco,rocha,tora,escudo loaded=4 cached=1 ' "$TMP/tg_esc.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/tg_esc.txt"
"$BIN" --q=low --alvo=boneco --giro=90 --time=0 --probe --no-volume >"$TMP/tg_b90.txt" 2>/dev/null
grep -q 'PROBE PASS check=body.pose target=boneco yaw_deg=90.00 ' "$TMP/tg_b90.txt"
grep -q 'PROBE PASS check=body.reset target=boneco cold=1 yaw_deg=90.00 yaw_kept=1 .*field_hash=e4c3c8c59a660537 finite=1' "$TMP/tg_b90.txt"
grep -q 'PROBE PASS check=targets.lifecycle order=boneco,rocha,tora,escudo,boneco loaded=4 cached=1 ' "$TMP/tg_b90.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/tg_b90.txt"
"$BIN" --q=low --alvo=boneco --giro-vel=-45 --time=2 --autofire=0 --fire-for=2 --probe --no-volume >"$TMP/tg_gv.txt" 2>/dev/null
grep -q 'PROBE PASS check=body.pose target=boneco yaw_deg=-90.00 ' "$TMP/tg_gv.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/tg_gv.txt"
"$BIN" --q=low --alvo=rocha --time=4 --next-after=2 --autofire=0 --fire-for=4 --probe --no-volume >"$TMP/tg_next.txt" 2>"$TMP/tg_next.err"
grep -q '^BODY target=tora t=4.000 ' "$TMP/tg_next.txt"
grep -q 'PROBE PASS check=targets.lifecycle order=tora,escudo,boneco,rocha,tora loaded=4 cached=2 ' "$TMP/tg_next.txt"
grep -q 'PROBE PASS check=targets.receiver lines=5 ' "$TMP/tg_next.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/tg_next.txt"
if grep -q 'unsupported option --next-after' "$TMP/tg_next.err"; then echo "next-after treated as deferred" >&2; exit 1; fi
"$BIN" --q=low --alvo=rocha --time=4 --reset-after=2 --autofire=0 --fire-for=4 --probe --no-volume >"$TMP/tg_reset.txt" 2>"$TMP/tg_reset.err"
grep -q 'PROBE PASS check=body.reset target=rocha cold=1 yaw_deg=0.00 yaw_kept=1 seed=15.01->26.32 seed_ok=1 geo_changed=1 ' "$TMP/tg_reset.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/tg_reset.txt"
TGSARGS="--q=low --alvo=rocha --time=4 --next-after=2 --autofire=0 --fire-for=4 --hud=0 --no-volume --window=640x360"
"$BIN" $TGSARGS --still="$TMP/tg_still_a.png" >"$TMP/tg_still_a.log" 2>/dev/null
"$BIN" $TGSARGS --still="$TMP/tg_still_b.png" >"$TMP/tg_still_b.log" 2>/dev/null
TGSA=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/tg_still_a.log")
TGSB=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/tg_still_b.log")
[ -n "$TGSA" ] && [ -n "$TGSB" ] && same_image "$TMP/tg_still_a.png" "$TMP/tg_still_b.png"
grep -q ' target=tora ' "$TMP/tg_still_a.log"
rm -f "$TMP/tg_still_a.png" "$TMP/tg_still_b.png"
"$BIN" --q=low --probe --time=0 --no-rock --no-volume >"$TMP/tg_norock.txt" 2>/dev/null
grep -q 'PROBE SKIP check=targets.lifecycle reason=disabled' "$TMP/tg_norock.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/tg_norock.txt"
echo "targets OK (prefabs/lifecycle/hud/receiver; all four initial --alvo; giro=90 yaw kept; giro-vel -45 -> -90; next-after tora switch; reset-after rock 3.70->15.01; switch still $TGSA)"

echo "== burnable looks (materials, deformation, GI, pool/drips, determinism) =="
"$BIN" --q=low --alvo=rocha --time=0 --probe >"$TMP/look_rocha.txt" 2>"$TMP/look_rocha.err"
grep -q 'PROBE PASS check=look.material target=rocha shaders=3 burn=1 pool=1 drip=1 surfaces=1 vertices=20252 indices=121500 materials=1 textures=1 surfaces_info=\[rocha:s40500:look0:alb1:nrm0:orm0\]' "$TMP/look_rocha.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/look_rocha.txt"
"$BIN" --q=low --alvo=tora --time=0 --probe >"$TMP/look_tora.txt" 2>"$TMP/look_tora.err"
grep -q 'PROBE PASS check=look.material target=tora shaders=3 burn=1 pool=1 drip=1 surfaces=1 vertices=12000 indices=67296 materials=1 textures=3 surfaces_info=\[tora:s22432:look1:alb1:nrm1:orm1\]' "$TMP/look_tora.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/look_tora.txt"
"$BIN" --q=low --alvo=escudo --time=0 --probe >"$TMP/look_escudo.txt" 2>"$TMP/look_escudo.err"
grep -q 'PROBE PASS check=look.material target=escudo shaders=3 burn=1 pool=1 drip=1 surfaces=1 vertices=20673 indices=109020 materials=1 textures=3 surfaces_info=\[escudo:s36340:look2:alb1:nrm1:orm1\]' "$TMP/look_escudo.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/look_escudo.txt"
"$BIN" --q=low --alvo=boneco --time=0 --probe >"$TMP/look_boneco.txt" 2>"$TMP/look_boneco.err"
grep -q 'PROBE PASS check=look.material target=boneco shaders=3 burn=1 pool=1 drip=1 surfaces=3 vertices=10314 indices=61680 materials=3 textures=4 surfaces_info=\[boneco:s9060:look3:alb0:nrm0:orm0,boneco_escudo_madeira:s6384:look1:alb1:nrm0:orm1,boneco_escudo_ferro:s5116:look2:alb1:nrm0:orm1\]' "$TMP/look_boneco.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/look_boneco.txt"
# Hot wood tora with residual fire (volume) repeated; GI off and no-volume variants differ.
LOOKARGS="--q=low --alvo=tora --time=6 --autofire=0 --fire-for=2 --hud=0 --cam=alvo --window=640x360"
"$BIN" $LOOKARGS --still="$TMP/look_hot_a.png" >"$TMP/look_hot_a.log" 2>/dev/null
"$BIN" $LOOKARGS --still="$TMP/look_hot_b.png" >"$TMP/look_hot_b.log" 2>/dev/null
LHA=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/look_hot_a.log")
LHB=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/look_hot_b.log")
[ -n "$LHA" ] && [ -n "$LHB" ] && same_image "$TMP/look_hot_a.png" "$TMP/look_hot_b.png"
"$BIN" $LOOKARGS --no-volume --still="$TMP/look_nv.png" >"$TMP/look_nv.log" 2>/dev/null
LNV=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/look_nv.log")
[ -n "$LNV" ] && [ "$LNV" != "$LHA" ]
# Fire GI contribution: rock at t6 lit by active fire light, --gi=0 differs.
"$BIN" --q=low --alvo=rocha --time=6 --autofire=0 --fire-for=6 --hud=0 --cam=rock --no-volume --window=640x360 --still="$TMP/look_gi_on.png" >"$TMP/look_gi_on.log" 2>/dev/null
"$BIN" --q=low --alvo=rocha --time=6 --autofire=0 --fire-for=6 --hud=0 --cam=rock --no-volume --gi=0 --window=640x360 --still="$TMP/look_gi0.png" >"$TMP/look_gi0.log" 2>/dev/null
LGION=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/look_gi_on.log")
LGI=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/look_gi0.log")
[ -n "$LGION" ] && [ -n "$LGI" ] && [ "$LGION" != "$LGI" ]
"$BIN" --q=low --alvo=tora --time=0 --studio --hud=0 --cam=alvo --no-volume --window=640x360 --still="$TMP/look_cool.png" >"$TMP/look_cool.log" 2>/dev/null
LCOOL=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/look_cool.log")
[ -n "$LCOOL" ] && [ "$LCOOL" != "$LNV" ]
# Boneco pose/parts: giro=90 changes the target look and is repeatable.
"$BIN" --q=low --alvo=boneco --time=0 --studio --hud=0 --cam=boneco --no-volume --window=640x360 --still="$TMP/look_b0.png" >"$TMP/look_b0.log" 2>/dev/null
"$BIN" --q=low --alvo=boneco --time=0 --studio --giro=90 --hud=0 --cam=boneco --no-volume --window=640x360 --still="$TMP/look_b90a.png" >"$TMP/look_b90a.log" 2>/dev/null
"$BIN" --q=low --alvo=boneco --time=0 --studio --giro=90 --hud=0 --cam=boneco --no-volume --window=640x360 --still="$TMP/look_b90b.png" >"$TMP/look_b90b.log" 2>/dev/null
LB0=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/look_b0.log")
LB90A=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/look_b90a.log")
LB90B=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/look_b90b.log")
[ -n "$LB0" ] && [ -n "$LB90A" ] && [ -n "$LB90B" ] && same_image "$TMP/look_b90a.png" "$TMP/look_b90b.png" && [ "$LB0" != "$LB90A" ]
rm -f "$TMP/look_hot_a.png" "$TMP/look_hot_b.png" "$TMP/look_nv.png" "$TMP/look_gi_on.png" "$TMP/look_gi0.png" "$TMP/look_cool.png" "$TMP/look_b0.png" "$TMP/look_b90a.png" "$TMP/look_b90b.png"
echo "burnable looks OK (4 targets bound; tora hot $LHA/no-vol $LNV/cool $LCOOL; rock gi $LGION/gi0 $LGI; boneco yaw 0 $LB0 / 90 $LB90A)"

echo "== GPU embers (counts, active fire, collision, determinism, --no-embers) =="
grep -q '^EMBERS count=25200 emitter_volume=1.05 emitted=0 max_speed=0 finite=1 hash=[0-9a-f]\{16\}$' "$TMP/probe.txt"
grep -q 'PROBE PASS check=embers.count count=25200 expected=25200 emitter_volume=1.05 base_embers=24000 capacity=48000' "$TMP/probe.txt"
grep -q 'PROBE SKIP check=embers.active reason=no_fire' "$TMP/probe.txt"
"$BIN" --q=low --time=0 --probe >"$TMP/em_t0.txt" 2>"$TMP/em_t0.err"
grep -q '^EMBERS count=6300 emitter_volume=1.05 emitted=0 max_speed=0 finite=1 hash=[0-9a-f]\{16\}$' "$TMP/em_t0.txt"
grep -q 'PROBE PASS check=embers.count count=6300 expected=6300 emitter_volume=1.05 base_embers=6000 capacity=12000' "$TMP/em_t0.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/em_t0.txt"
EMARGS="--q=low --time=3 --autofire=0 --fire-for=3 --no-dragon --no-rock --no-volume --probe"
"$BIN" $EMARGS >"$TMP/em_act_a.txt" 2>"$TMP/em_act_a.err"
"$BIN" $EMARGS >"$TMP/em_act_b.txt" 2>"$TMP/em_act_b.err"
grep -Eq '^EMBERS count=6300 emitter_volume=1\.05 emitted=[1-9][0-9]* max_speed=[0-9.]+ finite=1 hash=[0-9a-f]{16}$' "$TMP/em_act_a.txt"
grep -Eq '^PROBE PASS check=embers\.active count=6300 emitted=[1-9][0-9]* max_speed=[0-9.]+ finite=1 hash=[0-9a-f]{16} draw=1$' "$TMP/em_act_a.txt"
grep -q 'PROBE SKIP check=embers.collision reason=no_body' "$TMP/em_act_a.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/em_act_a.txt"
grep -E '^(EMBERS|PROBE)' "$TMP/em_act_a.txt" >"$TMP/em_act_a.rec"
grep -E '^(EMBERS|PROBE)' "$TMP/em_act_b.txt" >"$TMP/em_act_b.rec"
diff "$TMP/em_act_a.rec" "$TMP/em_act_b.rec" >/dev/null
EMHASH=$(sed -n 's/^EMBERS .*hash=\([0-9a-f]*\)$/\1/p' "$TMP/em_act_a.txt")
"$BIN" $EMARGS --no-embers >"$TMP/em_off.txt" 2>"$TMP/em_off.err"
grep -q '^EMBERS count=0 emitter_volume=1.05 emitted=0 max_speed=0 finite=1 hash=0$' "$TMP/em_off.txt"
grep -q 'PROBE PASS check=embers.disabled count=0 emitted=0 draw=0' "$TMP/em_off.txt"
grep -q 'PROBE SKIP check=embers.active reason=disabled' "$TMP/em_off.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/em_off.txt"
"$BIN" --q=low --time=0 --set=emitter_volume=1.5 --probe >"$TMP/em_vol.txt" 2>"$TMP/em_vol.err"
grep -q '^EMBERS count=9000 emitter_volume=1.5 emitted=0 max_speed=0 finite=1 hash=[0-9a-f]\{16\}$' "$TMP/em_vol.txt"
grep -q 'PROBE PASS check=embers.count count=9000 expected=9000 emitter_volume=1.5 base_embers=6000 capacity=12000' "$TMP/em_vol.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/em_vol.txt"
"$BIN" --q=low --alvo=rocha --time=2 --autofire=0 --fire-for=2 --no-volume --probe >"$TMP/em_col.txt" 2>"$TMP/em_col.err"
grep -q 'PROBE PASS check=embers.active count=6300 emitted=' "$TMP/em_col.txt"
grep -q '^EMBERS_COLLISION inside_volume=[1-9][0-9]* near_surface=[1-9][0-9]* inside_solid=[0-9]* min_sd=-*[0-9.]*$' "$TMP/em_col.txt"
grep -q 'PROBE PASS check=embers.collision inside_volume=[1-9][0-9]* near_surface=[1-9][0-9]* inside_solid=[0-9]* min_sd=-*[0-9.]*$' "$TMP/em_col.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/em_col.txt"
EMSTILL="--q=low --alvo=rocha --cam=rock --time=3 --autofire=0 --fire-for=3 --hud=0 --no-volume --window=640x360"
"$BIN" $EMSTILL --still="$TMP/em_still_a.png" >"$TMP/em_still_a.log" 2>/dev/null
"$BIN" $EMSTILL --still="$TMP/em_still_b.png" >"$TMP/em_still_b.log" 2>/dev/null
"$BIN" $EMSTILL --still="$TMP/em_still_off.png" --no-embers >"$TMP/em_still_off.log" 2>/dev/null
EH_A=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/em_still_a.log")
EH_B=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/em_still_b.log")
EH_OFF=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/em_still_off.log")
[ -n "$EH_A" ] && [ -n "$EH_B" ] && same_image "$TMP/em_still_a.png" "$TMP/em_still_b.png" && [ "$EH_A" != "$EH_OFF" ]
rm -f "$TMP/em_still_a.png" "$TMP/em_still_b.png" "$TMP/em_still_off.png"
echo "embers OK (count high=25200 low=6300 vol1.5=9000; active hash $EMHASH; collision ok; --no-embers count 0; still $EH_A != $EH_OFF)"

echo "== validation sim-view preview (deterministic, live fire) =="
"$BIN" --q=low --time=1 --autofire=0 --fire-for=1 --sim-view="$TMP/sv_a.png" >"$TMP/sv_a.log" 2>"$TMP/sv_a.err"
"$BIN" --q=low --time=1 --autofire=0 --fire-for=1 --sim-view="$TMP/sv_b.png" >"$TMP/sv_b.log" 2>"$TMP/sv_b.err"
grep -Eq '^SIMVIEW path=.* w=800 h=450 steps=56 file_sha256=[0-9a-f]{64} pixels_sha256=[0-9a-f]{64} .* sim_t=0\.983 frame=60 preset=low$' "$TMP/sv_a.log"
SVA=$(sed -n 's/^SIMVIEW .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/sv_a.log")
SVB=$(sed -n 's/^SIMVIEW .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/sv_b.log")
[ -n "$SVA" ] && [ -n "$SVB" ] && same_image "$TMP/sv_a.png" "$TMP/sv_b.png"
"$BIN" --q=low --time=0 --sim-view="$TMP/sv_cold.png" >"$TMP/sv_cold.log" 2>"$TMP/sv_cold.err"
SVC=$(sed -n 's/^SIMVIEW .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/sv_cold.log")
[ -n "$SVC" ] && [ "$SVC" != "$SVA" ]
grep -q 'max_hdr=0\.0080' "$TMP/sv_cold.log"
rm -f "$TMP/sv_a.png" "$TMP/sv_b.png" "$TMP/sv_cold.png"
echo "sim-view OK ($SVA)"

echo "== UI HUD + tunables panel stills (hud, firing, fold, seam, live values, --hud=0, determinism) =="
ui_fail() { echo "UI HUD/tunables stills FAILED: $1" >&2; exit 1; }
UIS="--q=low --window=800x450 --time=0"
"$BIN" $UIS --still="$TMP/hud_idle_a.png" >"$TMP/hud_idle_a.log" 2>"$TMP/hud_idle_a.err"
"$BIN" $UIS --still="$TMP/hud_idle_b.png" >"$TMP/hud_idle_b.log" 2>"$TMP/hud_idle_b.err"
grep -q 'hud=1' "$TMP/hud_idle_a.log" || ui_fail "hud idle hud flag"
HUI=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/hud_idle_a.log")
HUI2=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/hud_idle_b.log")
[ -n "$HUI" ] || ui_fail "hud idle empty"
[ -n "$HUI2" ] && same_image "$TMP/hud_idle_a.png" "$TMP/hud_idle_b.png" || ui_fail "hud idle nondeterministic"
UIFIRE="--q=low --window=800x450 --time=1 --autofire=0 --fire-for=2"
"$BIN" $UIFIRE --still="$TMP/hud_fire_a.png" >"$TMP/hud_fire_a.log" 2>"$TMP/hud_fire_a.err"
"$BIN" $UIFIRE --still="$TMP/hud_fire_b.png" >"$TMP/hud_fire_b.log" 2>"$TMP/hud_fire_b.err"
HUF=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/hud_fire_a.log")
HUF2=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/hud_fire_b.log")
[ -n "$HUF" ] || ui_fail "hud firing empty"
[ -n "$HUF2" ] && same_image "$TMP/hud_fire_a.png" "$TMP/hud_fire_b.png" || ui_fail "hud firing nondeterministic"
[ "$HUF" != "$HUI" ] || ui_fail "hud firing equals idle"
"$BIN" $UIS --panel --still="$TMP/ui_fold_a.png" >"$TMP/ui_fold_a.log" 2>"$TMP/ui_fold_a.err"
"$BIN" $UIS --panel --still="$TMP/ui_fold_b.png" >"$TMP/ui_fold_b.log" 2>"$TMP/ui_fold_b.err"
grep -q '^SHOT path=' "$TMP/ui_fold_a.log"
grep -q 'hud=1' "$TMP/ui_fold_a.log"
UIF=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/ui_fold_a.log")
UIFB=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/ui_fold_b.log")
[ -n "$UIF" ] || ui_fail "fold empty"
[ -n "$UIFB" ] && same_image "$TMP/ui_fold_a.png" "$TMP/ui_fold_b.png" || ui_fail "fold nondeterministic"
"$BIN" $UIS --hud=0 --still="$TMP/ui_clean.png" >"$TMP/ui_clean.log" 2>"$TMP/ui_clean.err"
grep -q 'hud=0' "$TMP/ui_clean.log"
UHC=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/ui_clean.log")
[ -n "$UHC" ] || ui_fail "clean empty"
[ "$UHC" != "$UIF" ] || ui_fail "fold equals clean"
[ "$UHC" != "$HUI" ] || ui_fail "hud idle equals clean"
"$BIN" $UIS --hud=0 --panel --still="$TMP/ui_h0p.png" >"$TMP/ui_h0p.log" 2>/dev/null
UH0P=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/ui_h0p.log")
[ -n "$UH0P" ] || ui_fail "hud0-panel empty"
same_image "$TMP/ui_h0p.png" "$TMP/ui_clean.png" || ui_fail "--hud=0 --panel not identical to clean"
LABFIRE_UI_TEST=unfold=0,scroll=60,active=0:0 \
    "$BIN" $UIS --panel --set=jet_speed=20 --still="$TMP/ui_seam_a.png" >"$TMP/ui_seam_a.log" 2>"$TMP/ui_seam_a.err"
LABFIRE_UI_TEST=unfold=0,scroll=60,active=0:0 \
    "$BIN" $UIS --panel --set=jet_speed=20 --still="$TMP/ui_seam_b.png" >"$TMP/ui_seam_b.log" 2>"$TMP/ui_seam_b.err"
grep -q 'hud=1' "$TMP/ui_seam_a.log"
UHA=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/ui_seam_a.log")
UHB=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/ui_seam_b.log")
[ -n "$UHA" ] || ui_fail "seam empty"
[ -n "$UHB" ] && same_image "$TMP/ui_seam_a.png" "$TMP/ui_seam_b.png" || ui_fail "seam nondeterministic"
[ "$UHA" != "$UIF" ] || ui_fail "seam equals folded"
[ "$UHA" != "$UHC" ] || ui_fail "seam equals clean"
LABFIRE_UI_TEST=unfold=0,scroll=24,active=0:0 \
    "$BIN" $UIS --panel --set=jet_speed=20 --still="$TMP/ui_exp20_a.png" >"$TMP/ui_exp20_a.log" 2>/dev/null
LABFIRE_UI_TEST=unfold=0,scroll=24,active=0:0 \
    "$BIN" $UIS --panel --set=jet_speed=20 --still="$TMP/ui_exp20_b.png" >"$TMP/ui_exp20_b.log" 2>/dev/null
LABFIRE_UI_TEST=unfold=0,scroll=24,active=0:0 \
    "$BIN" $UIS --panel --set=jet_speed=30 --still="$TMP/ui_exp30.png" >"$TMP/ui_exp30.log" 2>/dev/null
UIJ20=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/ui_exp20_a.log")
UIJ20B=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/ui_exp20_b.log")
UIJ30=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/ui_exp30.log")
[ -n "$UIJ20" ] || ui_fail "jet20 empty"
[ -n "$UIJ20B" ] && same_image "$TMP/ui_exp20_a.png" "$TMP/ui_exp20_b.png" || ui_fail "jet20 nondeterministic"
[ "$UIJ30" != "$UIJ20" ] || ui_fail "jet_speed=30 did not change rendered panel value"
[ "$UIJ20" != "$UIF" ] || ui_fail "jet20 equals folded"
LABFIRE_UI_TEST=unfold=1,unfold=2,active=1:7 \
    "$BIN" $UIS --panel --look=fire_on_smoke=3 --set=emitter_volume=1.5 --still="$TMP/ui_look_a.png" >"$TMP/ui_look_a.log" 2>/dev/null
LABFIRE_UI_TEST=unfold=1,unfold=2,active=1:7 \
    "$BIN" $UIS --panel --look=fire_on_smoke=3 --set=emitter_volume=1.5 --still="$TMP/ui_look_b.png" >"$TMP/ui_look_b.log" 2>/dev/null
UILA=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/ui_look_a.log")
UILB=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/ui_look_b.log")
[ -n "$UILA" ] || ui_fail "look empty"
[ -n "$UILB" ] && same_image "$TMP/ui_look_a.png" "$TMP/ui_look_b.png" || ui_fail "look nondeterministic"
[ "$UILA" != "$UHA" ] || ui_fail "look equals seam"
[ "$UILA" != "$UIF" ] || ui_fail "look equals folded"
LABFIRE_UI_TEST=unfold=1,unfold=2,active=1:7 \
    "$BIN" $UIS --panel --look=fire_on_smoke=4 --set=emitter_volume=1.5 --still="$TMP/ui_look4.png" >"$TMP/ui_look4.log" 2>/dev/null
UIL4=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/ui_look4.log")
[ -n "$UIL4" ] || ui_fail "look4 empty"
[ "$UIL4" != "$UILA" ] || ui_fail "fire_on_smoke=4 did not change rendered panel value"
"$BIN" $UIS --window=1024x768 --panel --still="$TMP/ui_narrow.png" >"$TMP/ui_narrow.log" 2>/dev/null
grep -Eq '^SHOT path=.* w=2048 h=1536 ' "$TMP/ui_narrow.log" || ui_fail "narrow window size"
rm -f "$TMP/hud_idle_a.png" "$TMP/hud_idle_b.png" "$TMP/hud_fire_a.png" "$TMP/hud_fire_b.png" \
    "$TMP/ui_fold_a.png" "$TMP/ui_fold_b.png" "$TMP/ui_clean.png" "$TMP/ui_h0p.png" \
    "$TMP/ui_seam_a.png" "$TMP/ui_seam_b.png" "$TMP/ui_exp20_a.png" "$TMP/ui_exp20_b.png" \
    "$TMP/ui_exp30.png" "$TMP/ui_look_a.png" "$TMP/ui_look_b.png" "$TMP/ui_look4.png" "$TMP/ui_narrow.png"
echo "UI HUD+tunables stills OK (hud $HUI; firing $HUF; fold $UIF; seam $UHA; clean/hud0-panel $UHC; jet20 $UIJ20 vs jet30 $UIJ30; look $UILA vs $UIL4; narrow 2048x1536)"

echo "== language selector (PT default / EN / ES click + CLI parity) =="
lang_fail() { echo "language selector FAILED: $1" >&2; exit 1; }
LANGUI="--q=low --window=800x450 --time=0 --hud=1"
"$BIN" $LANGUI --lang=en --still="$TMP/lang_en_cli.png" >"$TMP/lang_en_cli.log" 2>"$TMP/lang_en_cli.err"
LABFIRE_INPUT_TEST='move:33:39;mouse:left:down;mouse:left:up' \
    "$BIN" $LANGUI --still="$TMP/lang_en_click.png" >"$TMP/lang_en_click.log" 2>"$TMP/lang_en_click.err"
same_image "$TMP/lang_en_cli.png" "$TMP/lang_en_click.png" || lang_fail "EN click != --lang=en"
"$BIN" $LANGUI --lang=es --still="$TMP/lang_es_cli.png" >"$TMP/lang_es_cli.log" 2>"$TMP/lang_es_cli.err"
LABFIRE_INPUT_TEST='move:47:39;mouse:left:down;mouse:left:up' \
    "$BIN" $LANGUI --still="$TMP/lang_es_click.png" >"$TMP/lang_es_click.log" 2>"$TMP/lang_es_click.err"
same_image "$TMP/lang_es_cli.png" "$TMP/lang_es_click.png" || lang_fail "ES click != --lang=es"
"$BIN" $LANGUI --still="$TMP/lang_pt.png" >"$TMP/lang_pt.log" 2>/dev/null
if python3 "$IMG_CMP" "$TMP/lang_pt.png" "$TMP/lang_en_cli.png" >/dev/null 2>&1; then
    lang_fail "EN equals PT"
fi
if python3 "$IMG_CMP" "$TMP/lang_en_cli.png" "$TMP/lang_es_cli.png" >/dev/null 2>&1; then
    lang_fail "ES equals EN"
fi
"$BIN" --q=low --window=800x450 --time=0 --hud=1 --panel --lang=en --still="$TMP/lang_panel_en.png" >"$TMP/lang_panel_en.log" 2>/dev/null
grep -q '^SHOT path=' "$TMP/lang_panel_en.log" || lang_fail "EN panel still"
rm -f "$TMP"/lang_*.png "$TMP"/lang_*.log "$TMP"/lang_*.err
echo "language selector OK (PT/EN/ES; click parity exact; --lang=en/es; EN != ES; panel EN)"

echo "== HUD live state probes + runtime preset rebuild (--switch-to) =="
"$BIN" --q=low --time=1 --autofire=0 --fire-for=2 --probe --no-volume >"$TMP/hud_fire.txt" 2>/dev/null
grep -q 'PROBE PASS check=ui.hud visible=1 preset=low grid=128x64x64 voxels=0.5 fps=60 sim_hz=60 firing=1 target=ROCHA parts=0 done=0 alpha=0.0 boot=0 chips=7 panel=0' "$TMP/hud_fire.txt" || ui_fail "hud firing probe"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/hud_fire.txt" || ui_fail "hud firing probe summary"
"$BIN" --q=low --time=0 --alvo=boneco --probe --no-volume >"$TMP/hud_boneco.txt" 2>/dev/null
grep -q 'PROBE PASS check=ui.hud visible=1 preset=low grid=128x64x64 voxels=0.5 fps=60 sim_hz=60 firing=0 target=BONECO parts=14 done=0 alpha=0.0 boot=0 chips=7 panel=0' "$TMP/hud_boneco.txt" || ui_fail "hud boneco probe"
"$BIN" --q=low --time=80 --autofire=0 --fire-for=80 --alvo=tora --probe --no-volume >"$TMP/hud_done.txt" 2>/dev/null
grep -q 'PROBE PASS check=ui.hud visible=1 preset=low grid=128x64x64 voxels=0.5 fps=60 sim_hz=60 firing=0 target=TORA parts=0 done=1 alpha=1.0 boot=0 chips=7 panel=0' "$TMP/hud_done.txt" || ui_fail "hud done probe"
"$BIN" --q=low --time=0 --hud=0 --panel --probe --no-volume >"$TMP/hud_hidden.txt" 2>/dev/null
grep -q 'PROBE PASS check=ui.hud visible=0 preset=low ' "$TMP/hud_hidden.txt" || ui_fail "hud hidden probe"
"$BIN" --q=low --time=0 --panel --probe --no-volume >"$TMP/hud_panelprobe.txt" 2>/dev/null
grep -q 'PROBE PASS check=ui.hud visible=1 preset=low .* panel=1' "$TMP/hud_panelprobe.txt" || ui_fail "hud panel probe"
"$BIN" --q=low --switch-to=potato --switch-after=0.8 --profile=0.5 --quit-after=2.0 >"$TMP/sw_down.log" 2>"$TMP/sw_down.err"
grep -q '^PERF .* preset=low ' "$TMP/sw_down.log" || ui_fail "switch down before"
grep -Eq '^PERF .* preset=potato ' "$TMP/sw_down.log" || ui_fail "switch down after"
grep -q 'sync_readbacks=0' "$TMP/sw_down.log" || ui_fail "switch down sync"
grep -Eq '^PERF .* sync_readbacks=0 preset=potato ' "$TMP/sw_down.log" || ui_fail "switch down line"
"$BIN" --q=potato --switch-to=low --switch-after=0.8 --profile=0.5 --quit-after=2.0 >"$TMP/sw_up.log" 2>"$TMP/sw_up.err"
grep -q '^PERF .* preset=potato ' "$TMP/sw_up.log" || ui_fail "switch up before"
grep -Eq '^PERF .* preset=low ' "$TMP/sw_up.log" || ui_fail "switch up after"
grep -Eq '^PERF .* sync_readbacks=0 preset=low ' "$TMP/sw_up.log" || ui_fail "switch up line"
echo "HUD probes + preset rebuild OK (firing/boneco14/tora done/hidden/panel; switch low->potato->low sync_readbacks=0)"

echo "== dragon (geometry, pose/mouth-jet tracking, render, isolation) =="
grep -q 'PROBE PASS check=dragon.geometry valid=1 draws=20 meshes=19 verts=23532 tris=38596 body=150x28 body_v=4350 body_t=8344 spikes=58 wings=2 eyes=2 closed=168 outward_bad=0 finite=1 uv=1 indices=1 normals=1 bounds=(-19.6,-1.1,-9.1)..(2.7,9.0,9.1)' "$TMP/probe.txt"
grep -q 'PROBE PASS check=dragon.pose mouth0=(-4.7000,3.1500,0.0000) jet0=(0.9692,-0.2457,0.0168) mouth_fire=(-4.8169,3.2061,-0.0032) jet_fire=(0.9742,-0.2242,0.0267) mouth_move=0.1297 jaw=-0.6463 breath=0.0455 fire_breath=1.0000 head_ortho=1 mouth_match=1 spine=200' "$TMP/probe.txt"
grep -q 'PROBE PASS check=dragon.render ready=1 enabled=1 shader=1 textures=3 draws=20 items=20 verts_drawn=23753 map_ok=1' "$TMP/probe.txt"
"$BIN" --q=low --time=0 --probe --no-dragon --no-volume >"$TMP/dragon_off.txt" 2>/dev/null
grep -q 'PROBE SKIP check=dragon.geometry reason=disabled' "$TMP/dragon_off.txt"
grep -q 'PROBE SKIP check=dragon.pose reason=disabled' "$TMP/dragon_off.txt"
grep -q 'PROBE SKIP check=dragon.render reason=disabled' "$TMP/dragon_off.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/dragon_off.txt"
DSTILL="--q=low --window=640x360 --time=0 --hud=0 --cam=front --no-volume"
"$BIN" $DSTILL --still="$TMP/dragon_a.png" >"$TMP/dragon_a.log" 2>/dev/null
"$BIN" $DSTILL --still="$TMP/dragon_b.png" >"$TMP/dragon_b.log" 2>/dev/null
DA=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/dragon_a.log")
DB=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/dragon_b.log")
[ -n "$DA" ] && [ -n "$DB" ] && same_image "$TMP/dragon_a.png" "$TMP/dragon_b.png"
"$BIN" $DSTILL --no-dragon --still="$TMP/dragon_off.png" >"$TMP/dragon_off.log" 2>/dev/null
DO=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/dragon_off.log")
[ -n "$DO" ] && [ "$DO" != "$DA" ]
"$BIN" $DSTILL --studio --still="$TMP/dragon_studio.png" >"$TMP/dragon_studio.log" 2>/dev/null
DS=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/dragon_studio.log")
[ -n "$DS" ] && [ "$DS" != "$DA" ]
DFIRE="--q=low --window=640x360 --time=2 --autofire=0 --fire-for=3 --hud=0 --cam=side --no-volume"
"$BIN" $DFIRE --still="$TMP/dragon_fire.png" >"$TMP/dragon_fire.log" 2>/dev/null
DF=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/dragon_fire.log")
[ -n "$DF" ] && [ "$DF" != "$DA" ]
"$BIN" $DFIRE --no-dragon --still="$TMP/dragon_fire_off.png" >"$TMP/dragon_fire_off.log" 2>/dev/null
DFO=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/dragon_fire_off.log")
[ -n "$DFO" ] && [ "$DFO" != "$DF" ]
# Dragon mouth/jet drives Burnable heating: --no-dragon keeps the pre-dragon baseline.
"$BIN" --q=low --alvo=boneco --time=2 --autofire=0 --fire-for=2 --probe --eventos --no-dragon --no-volume >"$TMP/dragon_jc.txt" 2>/dev/null
grep -q 'PROBE PASS check=body.heat target=boneco melted=0.0002 avg_heat=0.0851 peak_heat=0.3211 peak_c=534 ' "$TMP/dragon_jc.txt"
grep -q '^EVENTO 0.367 fogo atingiu escudo (madeira): gás 1664 °C, jato 0.10, pele no fogo 52%, parte a 22 °C$' "$TMP/dragon_jc.txt"
grep -q '^EVENTO 0.400 fogo atingiu cabeça: gás 780 °C, jato 0.03, pele no fogo 17%, parte a 20 °C$' "$TMP/dragon_jc.txt"
grep -q '^EVENTO 1.567 o escudo está pelando: o boneco largaria o escudo aqui$' "$TMP/dragon_jc.txt"
rm -f "$TMP/dragon_a.png" "$TMP/dragon_b.png" "$TMP/dragon_off.png" "$TMP/dragon_studio.png" "${TMP}/dragon_fire.png" "$TMP/dragon_fire_off.png"
echo "dragon OK (geom 20 draws/4350 body verts/58 spikes/168 closed; pose mouth/jet; render 3 textures/20 draws; front $DA != off $DO, studio $DS; firing side $DF != off $DFO; no-dragon baseline reproduces pre-dragon body events)"

echo "== night world (sky, lights, moon shadow, ground/ridge, studio, orbit camera) =="
grep -q 'PROBE PASS check=world.geometry valid=1 render=1 shaders=5 draws=3 ground=600x600 ground_tex=1 ridge_rings=2 ridge_segs=220 ridge_tris=880 ridge_verts=2640 ridge_h=(3.0..52.0) shadow_size=2048 scorch=0.0000' "$TMP/probe.txt"
grep -q 'PROBE PASS check=world.lights moon_dir=(-0.5496,0.4997,-0.6695) moon_color=(0.6157,0.7059,1.0000) moon_energy=0.7003 studio_color=(1.0000,0.9560,0.9020) studio_energy=1.5915 studio=0 shadow_size=2048 shadow_max_distance=70 bias=0.05 normal_bias=1.5 mode=ortho' "$TMP/probe.txt"
grep -q 'PROBE PASS check=world.camera drag=1 wheel=1 pan=1 clamp=1 cine=1 cine_interrupt=1 focus_lost=1 limits=min3.0,max46.0,ground=0.08/0.2 presets=13' "$TMP/probe.txt"
grep -q 'PROBE PASS check=world.shadow ready=1 size=2048 texel=0.000488 coverage=.* rock_ok=1 mode=ortho' "$TMP/probe.txt"
grep -q 'PROBE PASS check=world.render ready=1 enabled=1 shaders=5 textures=1 ground_tex=1 draws=3 shadow=2048 map_ok=1' "$TMP/probe.txt"
"$BIN" --q=low --time=0 --probe --studio --no-volume >"$TMP/world_studio.txt" 2>/dev/null
grep -q 'PROBE PASS check=world.lights .* studio=1 ' "$TMP/world_studio.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/world_studio.txt"
"$BIN" --q=low --time=0 --probe --no-dragon --no-rock --no-volume >"$TMP/world_empty.txt" 2>/dev/null
grep -q 'PROBE PASS check=world.shadow ready=1 .*casters=0 .*rock_ok=0 ' "$TMP/world_empty.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/world_empty.txt"
WORLD="--q=low --window=640x360 --time=0 --hud=0 --cam=side --no-volume"
"$BIN" $WORLD --still="$TMP/world_a.png" >"$TMP/world_a.log" 2>/dev/null
"$BIN" $WORLD --still="$TMP/world_b.png" >"$TMP/world_b.log" 2>/dev/null
WA=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/world_a.log")
WB=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/world_b.log")
[ -n "$WA" ] && [ -n "$WB" ] && same_image "$TMP/world_a.png" "$TMP/world_b.png"
"$BIN" $WORLD --studio --still="$TMP/world_studio.png" >"$TMP/world_studio.log" 2>/dev/null
WS=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/world_studio.log")
[ -n "$WS" ] && [ "$WS" != "$WA" ]
"$BIN" --q=low --window=640x360 --time=0 --hud=0 --cam=top --no-volume --still="$TMP/world_top.png" >"$TMP/world_top.log" 2>/dev/null
WT=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/world_top.log")
[ -n "$WT" ] && [ "$WT" != "$WA" ]
"$BIN" $WORLD --no-dragon --still="$TMP/world_nodragon.png" >"$TMP/world_nodragon.log" 2>/dev/null
WN=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/world_nodragon.log")
[ -n "$WN" ] && [ "$WN" != "$WA" ]
"$BIN" --q=low --window=640x360 --time=4 --hud=0 --cam=cinema --no-volume --still="$TMP/world_cine_a.png" >"$TMP/world_cine_a.log" 2>/dev/null
"$BIN" --q=low --window=640x360 --time=4 --hud=0 --cam=cinema --no-volume --still="$TMP/world_cine_b.png" >"$TMP/world_cine_b.log" 2>/dev/null
WCA=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/world_cine_a.log")
WCB=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/world_cine_b.log")
[ -n "$WCA" ] && [ -n "$WCB" ] && same_image "$TMP/world_cine_a.png" "$TMP/world_cine_b.png"
[ "$WCA" != "$WA" ]
rm -f "$TMP/world_a.png" "$TMP/world_b.png" "$TMP/world_studio.png" "$TMP/world_top.png" "$TMP/world_nodragon.png" "$TMP/world_cine_a.png" "$TMP/world_cine_b.png"
echo "night world OK (world geom/lights/camera/shadow/render; studio probe; casters=0; side $WA != studio $WS, top $WT, no-dragon $WN; cinema t4 $WCA)"

echo "== dragon scene (breath envelope, impact/jet lights, point shadow atlas, override) =="
grep -q 'PROBE PASS check=scene.breath t1=(0.999415,0.983956,0.969207,8.862914,0.000000,0.666667,0.000000) t2=(0.015920,0.054410,0.033426,0.000000,0.000000,0.308913,0.308913) t3=(0.000254,0.001076,0.000181,0.000000,0.000000,0.143141,0.143141) allfire_t2=(1.000000,0.999907,0.999834,8.862914,0.000000,1.000000,0.000000) live=(0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000) live_match=1' "$TMP/probe.txt"
grep -q 'PROBE PASS check=scene.lights impact_color=(1.0000,0.4784,0.1647) jet_color=(1.0000,0.5412,0.2275) ranges=(60.0,40.0) atten=1.8 spec=0.60 bias=0.08 .*actual_imp=(.*)e=0.0000 .*ps_rendered=0 .*ps_bias=0.08' "$TMP/probe.txt"
"$BIN" --probe --q=low --time=1 --autofire=0 --fire-for=2 --no-volume >"$TMP/sc_t1.txt" 2>/dev/null
grep -q 'PROBE PASS check=scene.breath .*live=(0.999415,0.983956,0.969207,8.862914,0.000000,0.666667,0.000000) live_match=1' "$TMP/sc_t1.txt"
grep -q 'PROBE PASS check=scene.lights .*ps_rendered=1 ps_ready=1 ps_faces=6 ps_face=256 .*ps_rock_ok=1 ps_bias=0.08' "$TMP/sc_t1.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/sc_t1.txt"
"$BIN" --probe --q=low --time=2 --autofire=0 --fire-for=3 --no-volume >"$TMP/sc_t2.txt" 2>/dev/null
grep -q 'PROBE PASS check=scene.breath .*live=(1.000000,0.999907,0.999834,8.862914,0.000000,1.000000,0.000000) live_match=1' "$TMP/sc_t2.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/sc_t2.txt"
"$BIN" --probe --q=low --time=3 --autofire=0 --fire-for=1 --no-volume >"$TMP/sc_t3.txt" 2>/dev/null
grep -q 'PROBE PASS check=scene.breath .*live=(0.000254,0.001076,0.000181,0.000000,0.000000,0.143141,0.143141) live_match=1' "$TMP/sc_t3.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/sc_t3.txt"
"$BIN" --probe --q=low --time=2 --autofire=0 --fire-for=3 --no-volume --impact-light=1.5 >"$TMP/sc_ov.txt" 2>/dev/null
grep -q 'PROBE PASS check=scene.lights .*override=(3.5000,2.9773) actual_imp=([^)]*)e=1.5000 .*override_arg=1 ' "$TMP/sc_ov.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/sc_ov.txt"
"$BIN" --probe --q=low --time=2 --autofire=0 --fire-for=3 --no-volume --no-rock >"$TMP/sc_norock.txt" 2>/dev/null
grep -q 'PROBE PASS check=scene.lights .*ps_rendered=1 ps_ready=1 ps_faces=6 .*ps_rock_ok=0 ps_bias=0.08' "$TMP/sc_norock.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/sc_norock.txt"
"$BIN" --probe --q=low --time=0 --no-dragon --no-rock --no-volume >"$TMP/sc_nocast.txt" 2>/dev/null
grep -q 'PROBE PASS check=scene.lights .*actual_imp=.*e=0.0000 .*ps_rendered=0 .*' "$TMP/sc_nocast.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/sc_nocast.txt"
SCFIRE="--q=low --window=640x360 --time=2 --autofire=0 --fire-for=3 --hud=0 --cam=side --no-volume"
"$BIN" $SCFIRE --still="$TMP/sc_fire_a.png" >"$TMP/sc_fire_a.log" 2>/dev/null
"$BIN" $SCFIRE --still="$TMP/sc_fire_b.png" >"$TMP/sc_fire_b.log" 2>/dev/null
SCA=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/sc_fire_a.log")
SCB=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/sc_fire_b.log")
[ -n "$SCA" ] && [ -n "$SCB" ] && same_image "$TMP/sc_fire_a.png" "$TMP/sc_fire_b.png"
"$BIN" $SCFIRE --impact-light=1.5 --still="$TMP/sc_fire_ov.png" >"$TMP/sc_fire_ov.log" 2>/dev/null
SCO=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/sc_fire_ov.log")
[ -n "$SCO" ] && [ "$SCO" != "$SCA" ]
"$BIN" --q=low --window=640x360 --time=2 --autofire=0 --fire-for=3 --hud=0 --cam=side --no-volume --no-rock --still="$TMP/sc_fire_norock.png" >"$TMP/sc_fire_norock.log" 2>/dev/null
SCNR=$(sed -n 's/^SHOT .*file_sha256=\([0-9a-f]*\).*/\1/p' "$TMP/sc_fire_norock.log")
[ -n "$SCNR" ] && [ "$SCNR" != "$SCA" ]
rm -f "$TMP/sc_fire_a.png" "$TMP/sc_fire_b.png" "$TMP/sc_fire_ov.png" "$TMP/sc_fire_norock.png"
echo "dragon scene OK (breath timeline/live t1/t2/t3; lights/override/point shadow atlas; no-rock/no-casters; fire $SCA != override $SCO != no-rock $SCNR)"

echo "== input/camera (synthetic input, focus loss, F11, max-fps) =="
ICP="--q=low --window=640x360 --time=0 --hud=0 --cam=front --no-volume"
"$BIN" $ICP --studio --still="$TMP/ic_studio_cli.png" >"$TMP/ic_studio_cli.log" 2>/dev/null
LABFIRE_INPUT_TEST='key:l:tap' "$BIN" $ICP --still="$TMP/ic_studio_script.png" >"$TMP/ic_studio_script.log" 2>/dev/null
same_image "$TMP/ic_studio_cli.png" "$TMP/ic_studio_script.png"
LABFIRE_INPUT_TEST='key:l:tap;key:space:down;key:q:down;key:e:down;focuslost' "$BIN" $ICP --still="$TMP/ic_focus.png" >"$TMP/ic_focus.log" 2>/dev/null
same_image "$TMP/ic_studio_cli.png" "$TMP/ic_focus.png"
LABFIRE_INPUT_TEST='key:f11:tap' "$BIN" $ICP --still="$TMP/ic_f11.png" >"$TMP/ic_f11.log" 2>/dev/null
"$BIN" $ICP --still="$TMP/ic_base.png" >"$TMP/ic_base.log" 2>/dev/null
same_image "$TMP/ic_base.png" "$TMP/ic_f11.png"
LABFIRE_INPUT_TEST='key:h:tap' "$BIN" --q=low --window=640x360 --time=0 --hud=1 --no-volume --still="$TMP/ic_h_script.png" >"$TMP/ic_h_script.log" 2>/dev/null
"$BIN" --q=low --window=640x360 --time=0 --hud=0 --no-volume --still="$TMP/ic_h_cli.png" >"$TMP/ic_h_cli.log" 2>/dev/null
same_image "$TMP/ic_h_cli.png" "$TMP/ic_h_script.png"
"$BIN" --q=low --window=640x360 --time=0 --hud=0 --cam=alvo --alvo=tora --no-volume --still="$TMP/ic_t_cli.png" >"$TMP/ic_t_cli.log" 2>/dev/null
LABFIRE_INPUT_TEST='key:t:tap' "$BIN" --q=low --window=640x360 --time=0 --hud=0 --cam=alvo --no-volume --still="$TMP/ic_t_script.png" >"$TMP/ic_t_script.log" 2>/dev/null
same_image "$TMP/ic_t_cli.png" "$TMP/ic_t_script.png"
LABFIRE_INPUT_TEST='bogus;key:nope:down;move:x:2' "$BIN" --probe --q=low --time=0 --no-volume >"$TMP/ic_bad.txt" 2>"$TMP/ic_bad.err"
grep -q "LABFIRE_INPUT_TEST ignoring" "$TMP/ic_bad.err"
grep -q 'PROBE PASS check=input.script ' "$TMP/ic_bad.txt"
grep -q 'PROBE SUMMARY .*fail=0 .*exit=0' "$TMP/ic_bad.txt"
"$BIN" --q=low --max-fps=30 --profile=0.5 --quit-after=1.2 >"$TMP/ic_maxfps.log" 2>"$TMP/ic_maxfps.err"
grep -q '^PERF ' "$TMP/ic_maxfps.log"
grep -q 'sync_readbacks=0' "$TMP/ic_maxfps.log"
rm -f "$TMP"/ic_*.png "$TMP"/ic_*.log "$TMP"/ic_*.err
echo "input/camera OK (probe input.script/routing; L/H/T scripts == CLI; focus loss clears; F11 dry-run; bad script warns; max-fps 30)"

echo "== --profile / --quit-after (brief interactive launch) =="
"$BIN" --q=low --profile=0.5 --quit-after=1.2 >"$TMP/perf.log" 2>"$TMP/perf.err"
grep -q '^PERF t=' "$TMP/perf.log"
grep -q 'sync_readbacks=0' "$TMP/perf.log"
grep -Eq '^PERF .* post=[0-9]+\.[0-9]+ .* scene=[0-9]+\.[0-9]+ ' "$TMP/perf.log"
echo "profile/quit OK"

echo "== rapid probe teardown (20 runs) =="
i=0
while [ "$i" -lt 20 ]; do
    "$BIN" --probe --time=0 >"$TMP/rapid.txt" 2>"$TMP/rapid.err"
    grep -q 'PROBE PASS check=gpu.teardown leaked=0' "$TMP/rapid.txt"
    if grep -q 'remaining resource' "$TMP/rapid.err"; then
        echo "resource leak on rapid run $i" >&2
        cat "$TMP/rapid.err" >&2
        exit 1
    fi
    i=$((i + 1))
done
echo "rapid teardown OK"

echo "== missing required asset failure =="
cp "$MISSING" "$BACKUP"
mv "$MISSING" "$HIDDEN"
set +e
"$BIN" --probe >"$TMP/miss.out" 2>"$TMP/miss.err"
RC=$?
set -e
if [ "$RC" -ne 1 ]; then
    echo "expected exit 1 for missing asset, got $RC" >&2
    exit 1
fi
grep -q 'assets/labfire/textures/rock.png' "$TMP/miss.err"
mv "$HIDDEN" "$MISSING"
echo "missing asset failure OK"

echo "LabFire scaffold smoke: PASS"
