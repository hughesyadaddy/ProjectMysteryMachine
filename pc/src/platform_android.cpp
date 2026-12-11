// Android/Quest platform layer (shard s6_android_shell). Empty off Android.
#ifdef __ANDROID__
#include "platform_android.h"

const char* pc_android_data_dir(void)
{
    return "/sdcard/Android/data/com.lokey.scoobyvr/files";
}
#endif