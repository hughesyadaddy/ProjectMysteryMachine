// Android/Quest platform layer (shard s6_android_shell). Stub interface, Wave 0.
#ifndef PC_PLATFORM_ANDROID_H
#define PC_PLATFORM_ANDROID_H
#ifdef __ANDROID__
#ifdef __cplusplus
extern "C" {
#endif
// Directory holding the game data (files/ under the app's external storage).
const char* pc_android_data_dir(void);
#ifdef __cplusplus
}
#endif
#endif
#endif // PC_PLATFORM_ANDROID_H