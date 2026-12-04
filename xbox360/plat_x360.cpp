/* plat_x360.cpp — Xbox 360 platform (runtime/plat.h): a 1280x720 D3D9
 * device (drawn by gl_d3d9.cpp), XInput, XAudio2, threads, time.
 *
 * The runtime lives in the little-endian world (xbox360/tools/leswap.py):
 * whatever this file writes into its memory (the pad state, the screen size)
 * is stored little-endian, and the audio it mixes arrives as little-endian
 * 16-bit samples, swapped here for XAudio2.
 *
 * Game data: next to default.xex (game:\), or in game:\data\dayusadx\.
 * Controls: left stick / d-pad steer, A or RT accelerate, X or LT brake,
 * B back, Y change view, LB / RB (or d-pad up / down) shift, START start,
 * BACK the options menu. */
#include <xtl.h>
#include <xaudio2.h>
#include <string.h>
#include <stdio.h>
extern "C" {
#include "plat.h"
void rt_log(const char *fmt, ...);
void heartbeat_tick(void);
}

extern "C" int gld3d_init(IDirect3DDevice9 *dev, int w, int h);
extern "C" void gld3d_frame_end(void);
extern "C" ULONG DbgPrint(const char *format, ...);   /* kernel debug output (xenia.log) */

static IDirect3D9 *s_d3d;
static IDirect3DDevice9 *s_dev;
static LARGE_INTEGER s_freq, s_t0;
static char s_datadir[64] = "game:\\";
static const int BB_W = 1280, BB_H = 720;

static void put_le32(void *p, unsigned v)
{
    unsigned char *b = (unsigned char *)p;
    b[0] = (unsigned char)v; b[1] = (unsigned char)(v >> 8); b[2] = (unsigned char)(v >> 16); b[3] = (unsigned char)(v >> 24);
}

static void back_to_dashboard(void) { XLaunchNewImage(XLAUNCH_KEYWORD_DEFAULT_APP, 0); }

/* ---- start-up: the game on a thread with a big stack ----------------------
 * The game's call chains are deep with large frames (2 MB on the Vita); the
 * xex's main thread has 256 KB.  runtime/main.c's main() is compiled as
 * daytona_main for the 360 (build.py). */
extern "C" int daytona_main(int argc, char **argv);
extern "C" void lifted_dump_state(void);

/* a crash: what happened and where, into the log (addresses: tools/addr2sym.py
 * of the S3AIR port, with default.elf) */
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
    static volatile LONG once;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
    PCONTEXT c = ep->ContextRecord;
    PEXCEPTION_RECORD r = ep->ExceptionRecord;
    rt_log("\n*** CRASH: exception %08x at %08x, lr %08x, sp %08x", (unsigned)r->ExceptionCode, (unsigned)c->Iar,
           (unsigned)c->Lr, (unsigned)c->Gpr1);
    if (r->NumberParameters >= 2)
        rt_log(" (%s %08x)", r->ExceptionInformation[0] ? "write" : "read", (unsigned)r->ExceptionInformation[1]);
    rt_log("\n  code addresses on the stack:");
    {   /* return addresses left on the stack: values in the xex's code range */
        const unsigned *sp = (const unsigned *)(unsigned)c->Gpr1;
        int n = 0;
        for (int i = 0; i < 2048 && n < 24; i++) {
            unsigned v = sp[i];
            if (v >= 0x82000000u && v < 0x84000000u) { rt_log(" %08x", v); n++; }
        }
    }
    rt_log("\n");
    lifted_dump_state();
    return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI game_thread(LPVOID)
{
    SetUnhandledExceptionFilter(crash_filter);
    static char arg0[] = "default.xex";
    static char *argv[] = { arg0, nullptr };
    daytona_main(1, argv);
    back_to_dashboard();
    return 0;
}

int main()
{
    SetUnhandledExceptionFilter(crash_filter);
    HANDLE h = CreateThread(nullptr, 4 * 1024 * 1024, game_thread, nullptr, CREATE_SUSPENDED, nullptr);
    if (!h) return daytona_main(0, nullptr);
    XSetThreadProcessor(h, 0);
    ResumeThread(h);
    WaitForSingleObject(h, INFINITE);
    back_to_dashboard();
    return 0;
}

static DWORD WINAPI heartbeat_thread(LPVOID)
{
    for (;;) { Sleep(1); heartbeat_tick(); }
    return 0;
}

extern "C" int plat_init(void)
{
    D3DPRESENT_PARAMETERS pp;
    QueryPerformanceFrequency(&s_freq);
    QueryPerformanceCounter(&s_t0);
    atexit(back_to_dashboard);                    /* returning from main would reboot the console */
    {   /* the game files: next to default.xex, or in data\dayusadx */
        FILE *f = fopen("game:\\DAYTONA USA Deluxe.exe", "rb");
        if (f) fclose(f);
        else {
            f = fopen("game:\\data\\dayusadx\\DAYTONA USA Deluxe.exe", "rb");
            if (f) { fclose(f); strcpy(s_datadir, "game:\\data\\dayusadx\\"); }
        }
    }
    s_d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!s_d3d) return 0;
    memset(&pp, 0, sizeof pp);
    pp.BackBufferWidth = BB_W;
    pp.BackBufferHeight = BB_H;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.BackBufferCount = 1;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    if (FAILED(s_d3d->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &s_dev)))
        return 0;
    if (!gld3d_init(s_dev, BB_W, BB_H)) return 0;
    {   /* heartbeat + sampling profiler (runtime/heartbeat.c) on hardware thread 4 */
        HANDLE h = CreateThread(nullptr, 64 * 1024, heartbeat_thread, nullptr, CREATE_SUSPENDED, nullptr);
        if (h) { XSetThreadProcessor(h, 4); ResumeThread(h); CloseHandle(h); }
    }
    return 1;
}

extern "C" void plat_shutdown(void) { back_to_dashboard(); }

extern "C" void plat_fatal(const char *msg)
{
    rt_log("FATAL: %s\n", msg);
    DbgPrint("Daytona: %s\n", msg);
    if (s_dev) {   /* a red screen for a few seconds, then back to the dashboard */
        for (int i = 0; i < 300; i++) {
            s_dev->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(96, 0, 0), 1.0f, 0);
            s_dev->Present(nullptr, nullptr, nullptr, nullptr);
        }
    }
}

extern "C" const char *plat_data_dir(void) { return s_datadir; }
extern "C" void plat_fix_case(char *path) { (void)path; }   /* the 360's file systems ignore case */

extern "C" unsigned int plat_time_ms(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (unsigned int)((t.QuadPart - s_t0.QuadPart) * 1000 / s_freq.QuadPart);
}

extern "C" void plat_sleep_ms(unsigned int ms) { Sleep(ms); }

struct Job { void (*fn)(void *); void *arg; };
static DWORD WINAPI job_thread(LPVOID p)
{
    Job j = *(Job *)p;
    delete (Job *)p;
    j.fn(j.arg);
    return 0;
}
extern "C" void plat_thread_start(void (*fn)(void *), void *arg)
{
    Job *j = new Job{ fn, arg };
    HANDLE h = CreateThread(nullptr, 256 * 1024, job_thread, j, CREATE_SUSPENDED, nullptr);
    if (!h) { delete j; fn(arg); return; }
    XSetThreadProcessor(h, 2);                    /* the background jobs (music loads): another core */
    SetThreadPriority(h, THREAD_PRIORITY_BELOW_NORMAL);
    ResumeThread(h);
    CloseHandle(h);
}

extern "C" void plat_screen_size(int *w, int *h) { put_le32(w, BB_W); put_le32(h, BB_H); }

extern "C" void plat_swap(void)
{
    gld3d_frame_end();
    s_dev->Present(nullptr, nullptr, nullptr, nullptr);
}

extern "C" int plat_poll(PlatPad *pad)
{
    XINPUT_STATE st;
    unsigned int b = 0;
    int lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;
    memset(&st, 0, sizeof st);
    static int connected = -1, changes;
    static WORD last_buttons;
    DWORD res = XInputGetState(0, &st);
    if ((res == ERROR_SUCCESS) != (connected == 1)) {
        connected = res == ERROR_SUCCESS;
        rt_log("plat_x360: controller 1 %s\n", connected ? "connected" : "not connected");
    }
    if (res == ERROR_SUCCESS && st.Gamepad.wButtons != last_buttons && changes < 40) {
        changes++;
        rt_log("plat_x360: buttons %04x, triggers %d/%d, left stick %d,%d\n", st.Gamepad.wButtons,
               st.Gamepad.bLeftTrigger, st.Gamepad.bRightTrigger, st.Gamepad.sThumbLX, st.Gamepad.sThumbLY);
    }
    if (res == ERROR_SUCCESS) last_buttons = st.Gamepad.wButtons;
    if (res == ERROR_SUCCESS) {
        WORD w = st.Gamepad.wButtons;
        if (w & XINPUT_GAMEPAD_DPAD_UP) b |= PAD_UP;
        if (w & XINPUT_GAMEPAD_DPAD_DOWN) b |= PAD_DOWN;
        if (w & XINPUT_GAMEPAD_DPAD_LEFT) b |= PAD_LEFT;
        if (w & XINPUT_GAMEPAD_DPAD_RIGHT) b |= PAD_RIGHT;
        if (w & XINPUT_GAMEPAD_A) b |= PAD_CROSS;
        if (w & XINPUT_GAMEPAD_B) b |= PAD_CIRCLE;
        if (w & XINPUT_GAMEPAD_X) b |= PAD_SQUARE;
        if (w & XINPUT_GAMEPAD_Y) b |= PAD_TRIANGLE;
        if (w & XINPUT_GAMEPAD_LEFT_SHOULDER) b |= PAD_L;
        if (w & XINPUT_GAMEPAD_RIGHT_SHOULDER) b |= PAD_R;
        if (w & XINPUT_GAMEPAD_START) b |= PAD_START;
        if (w & XINPUT_GAMEPAD_BACK) b |= PAD_SELECT;
        lt = st.Gamepad.bLeftTrigger;
        rt = st.Gamepad.bRightTrigger;
        if (rt > 40) b |= PAD_CROSS;              /* the triggers as pedals */
        if (lt > 40) b |= PAD_SQUARE;
        lx = st.Gamepad.sThumbLX >> 8;            /* -128..127 */
        ly = -(st.Gamepad.sThumbLY >> 8);         /* the runtime counts down as positive */
        rx = st.Gamepad.sThumbRX >> 8;
        ry = -(st.Gamepad.sThumbRY >> 8);
        /* deadzone, rescaled so steering starts smoothly at its edge */
        lx = lx > 24 ? (lx - 24) * 127 / 103 : lx < -24 ? (lx + 24) * 128 / 104 : 0;
        ly = ly > 24 ? (ly - 24) * 127 / 103 : ly < -24 ? (ly + 24) * 128 / 104 : 0;
        if (b & PAD_LEFT) lx = -128;
        if (b & PAD_RIGHT) lx = 127;
    }
    put_le32(&pad->buttons, b);
    put_le32(&pad->lx, (unsigned)lx); put_le32(&pad->ly, (unsigned)ly);
    put_le32(&pad->rx, (unsigned)rx); put_le32(&pad->ry, (unsigned)ry);
    put_le32(&pad->ltrig, (b & PAD_SQUARE) ? 255 : 0);
    put_le32(&pad->rtrig, (b & PAD_CROSS) ? 255 : 0);
    return 1;
}

/* player 2: controller 2 (1P vs 2P) */
extern "C" int plat_poll2(PlatPad *pad)
{
    XINPUT_STATE st;
    unsigned int b = 0;
    int lx = 0;
    memset(&st, 0, sizeof st);
    if (XInputGetState(1, &st) != ERROR_SUCCESS) { memset(pad, 0, sizeof *pad); return 0; }
    WORD w = st.Gamepad.wButtons;
    if (w & XINPUT_GAMEPAD_DPAD_UP) b |= PAD_UP;
    if (w & XINPUT_GAMEPAD_DPAD_DOWN) b |= PAD_DOWN;
    if (w & XINPUT_GAMEPAD_DPAD_LEFT) b |= PAD_LEFT;
    if (w & XINPUT_GAMEPAD_DPAD_RIGHT) b |= PAD_RIGHT;
    if (w & XINPUT_GAMEPAD_A) b |= PAD_CROSS;
    if (w & XINPUT_GAMEPAD_B) b |= PAD_CIRCLE;
    if (w & XINPUT_GAMEPAD_X) b |= PAD_SQUARE;
    if (w & XINPUT_GAMEPAD_Y) b |= PAD_TRIANGLE;
    if (w & XINPUT_GAMEPAD_LEFT_SHOULDER) b |= PAD_L;
    if (w & XINPUT_GAMEPAD_RIGHT_SHOULDER) b |= PAD_R;
    if (w & XINPUT_GAMEPAD_START) b |= PAD_START;
    if (w & XINPUT_GAMEPAD_BACK) b |= PAD_SELECT;
    if (st.Gamepad.bRightTrigger > 40) b |= PAD_CROSS;
    if (st.Gamepad.bLeftTrigger > 40) b |= PAD_SQUARE;
    lx = st.Gamepad.sThumbLX >> 8;
    lx = lx > 24 ? (lx - 24) * 127 / 103 : lx < -24 ? (lx + 24) * 128 / 104 : 0;
    if (b & PAD_LEFT) lx = -128;
    if (b & PAD_RIGHT) lx = 127;
    put_le32(&pad->buttons, b);
    put_le32(&pad->lx, (unsigned)lx); put_le32(&pad->ly, 0);
    put_le32(&pad->rx, 0); put_le32(&pad->ry, 0);
    put_le32(&pad->ltrig, (b & PAD_SQUARE) ? 255 : 0);
    put_le32(&pad->rtrig, (b & PAD_CROSS) ? 255 : 0);
    return 1;
}

/* ---- audio: XAudio2, a feeder thread keeping 3 buffers queued ------------ */
static PlatAudioCb s_cb;
static CRITICAL_SECTION s_cs;
static IXAudio2 *s_xa;
static IXAudio2SourceVoice *s_voice;
#define NBUF 3
#define BUFFRAMES 1024

static DWORD WINAPI audio_thread(LPVOID)
{
    static short buf[NBUF][BUFFRAMES * 2];
    int cur = 0;
    for (;;) {
        XAUDIO2_VOICE_STATE vs;
        s_voice->GetState(&vs);
        if (vs.BuffersQueued >= NBUF) { Sleep(2); continue; }
        EnterCriticalSection(&s_cs);
        s_cb(buf[cur], BUFFRAMES);
        LeaveCriticalSection(&s_cs);
        for (int i = 0; i < BUFFRAMES * 2; i++) {   /* little-endian samples -> native */
            unsigned short v = (unsigned short)buf[cur][i];
            buf[cur][i] = (short)((v >> 8) | (v << 8));
        }
        XAUDIO2_BUFFER xb;
        memset(&xb, 0, sizeof xb);
        xb.AudioBytes = BUFFRAMES * 4;
        xb.pAudioData = (const BYTE *)buf[cur];
        s_voice->SubmitSourceBuffer(&xb);
        cur = (cur + 1) % NBUF;
        {
            static unsigned submitted;
            if (++submitted == 1 || submitted == 1000) rt_log("plat_x360: audio buffer %u submitted\n", submitted);
        }
    }
    return 0;
}

extern "C" void plat_audio_start(PlatAudioCb cb)
{
    WAVEFORMATEX wf;
    IXAudio2MasteringVoice *master;
    InitializeCriticalSection(&s_cs);
    if (FAILED(XAudio2Create(&s_xa, 0, XAUDIO2_DEFAULT_PROCESSOR)) ||
        FAILED(s_xa->CreateMasteringVoice(&master, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE, 0, 0, nullptr))) {
        rt_log("plat_x360: XAudio2 unavailable, no sound\n");
        return;
    }
    memset(&wf, 0, sizeof wf);
    wf.wFormatTag = WAVE_FORMAT_PCM; wf.nChannels = 2; wf.nSamplesPerSec = 44100; wf.wBitsPerSample = 16;
    wf.nBlockAlign = 4; wf.nAvgBytesPerSec = 44100 * 4;
    if (FAILED(s_xa->CreateSourceVoice(&s_voice, &wf, 0, XAUDIO2_DEFAULT_FREQ_RATIO, nullptr, nullptr, nullptr))) {
        rt_log("plat_x360: CreateSourceVoice failed, no sound\n");
        return;
    }
    s_voice->Start(0, XAUDIO2_COMMIT_NOW);
    rt_log("plat_x360: XAudio2 started (44100 Hz stereo)\n");
    s_cb = cb;
    HANDLE h = CreateThread(nullptr, 64 * 1024, audio_thread, nullptr, CREATE_SUSPENDED, nullptr);
    if (h) { XSetThreadProcessor(h, 3); ResumeThread(h); CloseHandle(h); }
}

extern "C" void plat_audio_lock(void) { if (s_cb) EnterCriticalSection(&s_cs); }
extern "C" void plat_audio_unlock(void) { if (s_cb) LeaveCriticalSection(&s_cs); }
extern "C" void plat_debug_stack(int maxf) { (void)maxf; }
