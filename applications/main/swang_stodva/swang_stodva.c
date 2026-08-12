#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <apps_menu/apps_menu.h>

#define TAG "swang_stodva"

typedef enum {
    SwangStodvaThreadFlagExit = 1 << 0,
} SwangStodvaThreadFlag;

static bool swang_stodva_signal_callback(uint32_t signal, void* arg, void* context) {
    UNUSED(arg);
    furi_check(context);

    FuriThreadId* thread_id = context;
    if(signal == FuriSignalExit) {
        furi_thread_flags_set(thread_id, SwangStodvaThreadFlagExit);
        return true;
    }
    return false;
}

int32_t swang_stodva_app(void* arg) {
    UNUSED(arg);
    FURI_LOG_I(TAG, "swang-stodva app starting (skeleton — no BLE central yet)");

    FuriThread* thread = furi_thread_get_current();
    furi_thread_set_signal_callback(thread, swang_stodva_signal_callback, thread);

    while(1) {
        uint32_t flags = furi_thread_flags_wait(
            SwangStodvaThreadFlagExit, FuriFlagWaitAny, FuriWaitForever);
        furi_check((flags & FuriFlagError) == 0);
        if(flags & SwangStodvaThreadFlagExit) break;
    }

    FURI_LOG_I(TAG, "swang-stodva app exiting");
    return 0;
}
