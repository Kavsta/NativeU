# Historical Wii U compatibility baseline

These results predate the shared runtime updates. Record each item separately
for each framework build, game and Mac model.

| Check | Wind Waker HD EU v0 | Paper Mario: Color Splash |
|---|---|---|
| Profile / executable analysis | Validated baseline profile | Profile exists; native project builds |
| Native launch / title screen | Cemu-derived port is the established playable baseline | Coherent title-screen art recorded |
| First controllable gameplay | Record a reproducible checkpoint before claiming full support | Not verified; last recorded run stalled after title input |
| Main rendering | Baseline for WWHD; broader GX2 coverage needs feature-level evidence | Blocked after title transition by unbound pixel uniform block in GX2/PM4 path |
| Video | Needs a dedicated pass record | 607 frames decoded; visible playback not verified |
| Audio / input / save and reload | Needs dedicated pass records | Audio and save/reload not verified; reliable gameplay input not verified |
| Mac and macOS coverage | Record exact hardware and OS | Development Mac only; wider coverage unestablished |

Collaborator reports of shader caching, hardware video decoding, renderer optimizations, direct Metal, and a Wind Waker title-screen boot remain unverified here until committed, reviewed, and reproduced.
