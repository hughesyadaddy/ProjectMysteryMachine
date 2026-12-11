// Thin OpenXR-shaped interface the VR mode talks to. Two backends:
//   mock     vr_xr_mock.cpp: in-process scripted head and Touch, no runtime
//   questvr  vr_xr_qvr.cpp: Quest VR Core's questvr library (OpenXR: SteamVR,
//            Meta Link, or questvr's mock runtime through XR_RUNTIME_JSON)
// The game side (vr.cpp) only sees this header. Poses are in the seated
// reference space, OpenXR conventions: meters, +X right, +Y up, +Z back;
// quaternions x, y, z, w.
#ifndef PC_VR_XR_H
#define PC_VR_XR_H

struct VrxPose
{
    float q[4]; // x, y, z, w
    float p[3];
};

// Field of view of one eye: angles in radians, left and down negative.
struct VrxFov
{
    float left, right, up, down;
};

struct VrxView
{
    VrxPose pose;
    VrxFov fov;
};

struct VrxFrame
{
    long long index;
    double predictedTime; // seconds
    double period;        // display period, seconds
    VrxPose head;
    VrxView views[2];     // 0 left, 1 right
    int shouldRender;     // 0: draw nothing, still end the frame
    double poseReadUs;    // when the views were latched (backend clock), 0 if unknown
};

struct VrxInitInfo
{
    const char* backend;  // "mock" or "questvr"
    float eyeScale;       // times the recommended eye size
    const char* csvPath;  // backend telemetry CSV (questvr), or NULL
    const char* iniPath;  // vr.ini (questvr reads eye scale and seated/standing from it at create)
};

// An eye image of the current frame to draw into. color 0: the backend has
// no images (mock): the game draws into its own eye buffers.
struct VrxEyeImage
{
    unsigned int color, depth; // GL texture names
    int width, height;
};

struct VrxEndInfo
{
    unsigned long long simTick;
    float nearM, farM;    // depth range drawn with, meters
    int skip;             // submit no layers (nothing drawn)
};

// Touch through the backend's mapper, as a GameCube pad (PAD_BUTTON_* bits,
// sticks -127..127, triggers 0..255), plus mapper and session events.
enum
{
    VRX_EVT_MODMENU = 1,  // menu held
    VRX_EVT_RECENTER = 2, // stick click held
};
struct VrxInput
{
    int active;           // controllers present this tick
    unsigned short buttons;
    int sx, sy, cx, cy;
    int tl, tr;
    unsigned int events;  // VRX_EVT_*
    int visible;          // 0: headset off / not focused: pause the game
    int stateChanges;     // session state changes seen this tick
    int rawRy;            // right Touch stick Y as the runtime reported it (x100), before any zeroing
    int rawRx;            // right Touch stick X (x100), raw: M8 orbit (questvr's own turn is off)
    int thumbs;           // Touch stick clicks held: 1 left, 2 right (M8 noclip combo)
    int gripL;            // left Touch grip (x100): M9 second way to Start / F1 menu without the Menu button
};

// 0 on failure: the game stays flat.
int vrx_init(const VrxInitInfo* info);
void vrx_shutdown(void);
const char* vrx_backend_name(void);
// The eye image size to draw at (recommended x eyeScale).
void vrx_eye_size(int* w, int* h);
// Once per game tick: session events and controllers.
int vrx_poll(VrxInput* in);
// One display frame: wait, begin, and the views predicted for its display time.
// 0: no frame (session not running); do not end it.
int vrx_wait_begin_frame(VrxFrame* f);
// Views for the frame again, as late as possible (just before drawing). The
// last latch before vrx_end_frame is the pose that is submitted.
int vrx_locate_views(VrxFrame* f);
int vrx_acquire_eye(int eye, VrxEyeImage* out);
void vrx_release_eye(int eye);
void vrx_end_frame(const VrxFrame* f, const VrxEndInfo* e);
// Haptics: amplitude 0..1 for seconds on both hands; amplitude 0 stops.
void vrx_rumble(float amplitude, float seconds);
void vrx_recenter(void);
// ---- Layers, fades, comfort, vr.ini (questvr 0.2). The mock backend has
// none of these: vrx_has_layers() is 0 and vr.cpp composites the HUD, the
// theater room, fades and turning into the eyes itself (the game-side
// versions). Every function below is a no-op returning 0 without them.
int vrx_has_layers(void);

// A quad shown in the play space. HUD: lazy follow (re-centres once the head
// leaves followDeg). Theater: placed in front of the head when it appears,
// then world-locked; exclusive (no 3D scene behind it).
struct VrxQuad
{
    int visible;
    float widthM, distanceM, heightOffsetM, followDeg;
    // M11: world != 0 places a QUAD at pose (play space, faces +Z of the pose) instead of following the head.
    int world;
    VrxPose pose;
    // M11: blank != 0 (theater): a tiny black layer, only so questvr hides the 3D scene (exclusive) while the
    // content is shown on the HUD quad placed in line with the room.
    int blank;
};
enum
{
    VRX_LAYER_HUD = 0,
    VRX_LAYER_THEATER = 1,
};
// tex: a GL texture name (premultiplied alpha), copied into the layer now.
// tex 0 keeps the last content.
void vrx_layer_update(int which, unsigned int tex, int texW, int texH, const VrxQuad* q);
// Where the layer was last shown (play space); 0 if never shown.
int vrx_layer_pose(int which, VrxPose* pose, float size[2]);
// Laser from a hand's aim pose (hand 0 left, 1 right), lengthM long.
void vrx_laser(int visible, int hand, float lengthM);
// Fade to black: alpha 0..1 over seconds (0: cut).
void vrx_fade_to(float alpha, float seconds);
// Head inside geometry by this many meters (black at 0.10 m).
void vrx_wall_penetration(float meters);
float vrx_get_fade(void);

struct VrxComfort
{
    int turnMode;           // 0 off, 1 snap, 2 smooth (right stick X)
    float snapDeg;          // 30 / 45 / 90
    float smoothDegPerSec;
    int vignette;           // tunnel vignette on artificial motion
    float vignetteStrength; // 0..1
    int standing;           // 0 seated, 1 standing
    float heightOffsetM;    // eye height added (seated or standing)
    int moveHand;           // left stick relative to: 0 the head, 1 the hand
    int hand;               // moveHand: 0 left, 1 right
    float haptics;          // 0..1
};
struct VrxComfortState
{
    int valid;
    float turnDelta;        // radians this tick, + = left (the game turns its rig)
    float moveVel[3];       // play space, m/s, from the left stick (head or hand relative)
    float vignette;
    int snaps;
};
// Apply comfort settings live (1 when the backend does turning and vignette).
int vrx_comfort_set(const VrxComfort* c);
int vrx_comfort_state(VrxComfortState* st);
// Hand aim poses in the play space.
struct VrxHands
{
    int valid[2];
    VrxPose aim[2];
};
int vrx_hands(VrxHands* h);
// vr.ini: load (comfort + [bindings] + [input] + [haptics]) and apply; save.
// 0 when the backend has no config (mock) or the file is missing (defaults).
int vrx_config_load(const char* path, VrxComfort* out);
// kv: NULL-terminated key/value pairs for the game's own [no100f] section (questvr 0.2.2 keeps them).
int vrx_config_save(const char* path, const VrxComfort* c, const char* const* kv);
// Telemetry marker for questvr's checker (load_begin/_end, cutscene_begin/_end, warp, pause, resume).
void vrx_marker(const char* event);
// The sound listener in play space (questvr's qvr_get_listener): 1 = valid.
int vrx_listener(float* pos, float* fwd, float* up, float* right);
// The active Touch -> pad mapping as text lines (for the F1 menu).
int vrx_bindings_text(char* buf, int n);
// Camera motion the player didn't make with the sticks (the follow rig): 0..1, drives the vignette.
void vrx_artificial_motion(float amount);
// An F1 menu / pause is open: no vignette, turning or movement from the backend (questvr 0.2.1).
void vrx_comfort_suppress(int mode); // 0 normal, 1 menu (vignette, turn, move), 2 vignette only (M11: noclip)
// M11: recenters done through vrx_recenter so far (the theater is placed again after one).
int vrx_recenter_count(void);

// Backend table (vr_xr.cpp picks one).
struct VrxBackend
{
    const char* name;
    int (*init)(const VrxInitInfo*);
    void (*shutdown)(void);
    void (*eye_size)(int*, int*);
    int (*poll)(VrxInput*);
    int (*wait_begin_frame)(VrxFrame*);
    int (*locate_views)(VrxFrame*);
    int (*acquire_eye)(int, VrxEyeImage*);
    void (*release_eye)(int);
    void (*end_frame)(const VrxFrame*, const VrxEndInfo*);
    void (*rumble)(float, float);
    void (*recenter)(void);
    const struct VrxExtras* extras; // NULL: no layers, comfort or config
};
struct VrxExtras
{
    void (*layer_update)(int, unsigned int, int, int, const VrxQuad*);
    int (*layer_pose)(int, VrxPose*, float*);
    void (*laser)(int, int, float);
    void (*fade_to)(float, float);
    void (*wall)(float);
    float (*get_fade)(void);
    int (*comfort_set)(const VrxComfort*);
    int (*comfort_state)(VrxComfortState*);
    int (*hands)(VrxHands*);
    int (*config_load)(const char*, VrxComfort*);
    int (*config_save)(const char*, const VrxComfort*, const char* const*);
    int (*bindings_text)(char*, int);
    void (*artificial)(float);
    void (*comfort_suppress)(unsigned int); // 0.2.1: QVR_COMFORT_SUPPRESS_* (0 = normal)
    void (*marker)(const char*);            // 0.2.2: qvr_telemetry_marker
    int (*listener)(float* pos, float* fwd, float* up, float* right); // qvr_get_listener (play space); 1 = valid
};
extern const VrxBackend g_vrxMock;
#ifdef PC_HAVE_QUESTVR
extern const VrxBackend g_vrxQuestvr;
#endif

#endif
