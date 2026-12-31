#pragma once
// Host-only shims for testing the real VideoPlayer loop. Never included by devkitPro.
#ifdef __SWITCH__
#error Host shim must not be included in Switch builds
#endif
#include <atomic>
#include <cstdint>
using u64=std::uint64_t;
struct PadState {};
struct HidAnalogStickState {int x=0,y=0;};
enum AppletType {AppletType_Application,AppletType_SystemApplication};
enum : u64 {
    HidNpadButton_A=1,HidNpadButton_B=2,HidNpadButton_Left=4,HidNpadButton_Right=8,
    HidNpadButton_Down=16,HidNpadButton_Up=32,HidNpadButton_X=64,HidNpadButton_L=128,
    HidNpadButton_R=256,HidNpadButton_ZL=512,HidNpadButton_ZR=1024,HidNpadButton_Plus=2048,
    HidNpadButton_Minus=4096
};
inline std::atomic<bool> hostActive{true},hostMediaPlaying{false};
inline std::atomic<u64> hostButtons{0};
inline void padInitializeDefault(PadState*){}
inline void padUpdate(PadState*){}
inline u64 padGetButtonsDown(PadState*){return hostButtons.exchange(0);}
inline u64 padGetButtons(PadState*){return 0;}
inline HidAnalogStickState padGetStickPos(PadState*,int){return {};}
inline bool appletMainLoop(){return hostActive.load();}
inline AppletType appletGetAppletType(){return AppletType_Application;}
inline void appletSetMediaPlaybackState(bool playing){hostMediaPlaying.store(playing);}
