// VR mode (opt-in: --vr or [vr] enabled = 1). C interface shared by the game
// code (gnu++98), the platform layer (pc/src) and the renderer (pc/rw).
// Everything here does nothing unless VR is on, so flat play is unchanged.
#ifndef PC_VR_H
#define PC_VR_H

#ifdef __cplusplus
extern "C" {
#endif

// main.cpp: --vr on the command line.
void pc_vr_request(int on);
// VR mode is on (--vr or [vr] enabled = 1, and the backend started).
int pc_vr_on(void);
// --vr or [vr] enabled = 1, before the runtime is tried (window setup).
int pc_vr_wanted(void);

// xCameraUpdate (game): the RenderWare camera the game's view uses.
void pc_vr_note_main_camera(void* rwCamera);
int pc_vr_is_main_camera(const void* rwCamera);

// pc_dbg_camera (game): replaces the game camera's matrix (RenderWare layout,
// 16 floats: right, flags, up, pad, at, pad, pos, pad) with the comfort rig's.
// player is Scooby's position; returns 1 when it wrote m.
int pc_vr_rig_camera(float* m, const float* player, float dt);

// PADRead: VR consumes the C-stick (snap turn, rig distance) and adds Touch
// later; the game sees what is left.
void pc_vr_pad(unsigned short* buttons, int* sx, int* sy, int* cx, int* cy);

// rw_camera: the culling camera of the main view. Writes the matrix to cull
// with (RenderWare layout, 16 floats) and the view window (2 floats); 0 when
// the camera is drawn as the game set it.
int pc_vr_cull_override(const void* rwCamera, float* m, float* viewWindow);

// pc_render_present: replays the recorded frame for each eye and display frame.
void pc_vr_frame_end(void);
// gpu_fmv_frame: a movie frame (in the HUD buffer) goes to the theater screen.
void pc_vr_movie_frame(void);
// draw_overlay (F1 menu, readouts): pixels per font pixel in the HUD buffer so
// the text has a cap height of 20+ eye pixels; 0 when flat.
int pc_vr_overlay_scale(int hudW, int hudH);
// PADRead, first thing (also while the F1 menu has the input): Touch drives
// the menu (hold menu: open/close; stick, A, B inside it).
void pc_vr_input_tick(void);
// PADControlMotor: the game's rumble (logged, and sent to Touch).
void pc_vr_rumble(int chan, unsigned int command);

// The game (zPCDebug.cpp): what it is doing, for the VR view mode.
enum
{
    PC_VRG_IN_SCENE = 1,    // in a level, the player exists
    PC_VRG_PAUSED = 2,
    PC_VRG_CUTSCENE = 4,    // a cutscene manager is running
    PC_VRG_PATHCAM = 8,     // the game camera runs along a path
    PC_VRG_LOADING = 16,
    PC_VRG_MOVIE = 32,
    PC_VRG_NOCONTROL = 64,  // the player has no control (scripted)
    PC_VRG_FRONTEND = 128,  // title, menus, boot
    PC_VRG_DEBUGCAM = 256,  // noclip or the free camera
    PC_VRG_NOTPLAYING = 512, // game state other than play (game over, ...)
    PC_VRG_NOCLIP = 1024     // M8: noclip (in VR it flies on the comfort rig, not the free camera)
};
int pc_vr_game_flags(void);
void pc_vr_pad_thumbs(int bits);           /* gamepad L3 = 1, R3 = 2 (M8 noclip combo) */
int pc_vr_noclip_input(float* move);       /* Touch: forward, strafe, up, fast; 1 if VR noclip flies on the rig */
void pc_vr_observe_camera(const float* m); /* the game's own camera each frame (theater jump cuts) */

// xSndSetFrame (game sound listener, RenderWare layout: right points screen
// left): in VR the head pose replaces the camera. Returns 1 when it did.
int pc_vr_listener(float* right, float* up, float* at, float* pos);

// F1 menu, VR pages (debug_menu.cpp): VR SETTINGS rows (label with value),
// change a row (dir -1/+1, 0 = activate), the CONTROLS text. Rows 0 when flat.
int pc_vr_menu_rows(void);
void pc_vr_menu_row(int i, char* buf, int n);
void pc_vr_menu_change(int i, int dir);
const char* pc_vr_controls_text(void);
// The laser (vr.cpp): the menu line it points at; click = trigger pressed.
// Returns 1 when the line is a menu row.
int pc_debug_menu_point(int line, int click);

// xCamera.cpp (game): a ray against the camera's collision world. Returns the
// distance to the first hit, or maxT when nothing is hit.
float pc_cam_env_ray(const float* origin, const float* dir, float maxT);

#ifdef __cplusplus
}
#endif

#endif
