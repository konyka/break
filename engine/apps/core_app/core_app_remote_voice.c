#include "core_app_remote_voice.h"

#include <string.h>

BreakRuntimeError core_app_remote_capture_create(const CoreAppConfig *app_config,
                                                 AudioSystem *reference,
                                                 CoreAppVoice **out) {
    if (!app_config || !reference || !out) return BREAK_RUNTIME_INVALID;
    *out = NULL;
    if (app_config->voice_mode == CORE_APP_VOICE_OFF) return BREAK_RUNTIME_OK;
    const AudioBackend capture_backend = app_config->voice_mode == CORE_APP_VOICE_FAKE
                                             ? AUDIO_BACKEND_FAKE
                                             : app_config->voice_null_capture
                                                   ? AUDIO_BACKEND_NULL
                                                   : AUDIO_BACKEND_DEFAULT;
    CoreAppVoiceConfig config = core_app_voice_default_config(reference, capture_backend);
    config.aligner_sinc = app_config->voice_aligner_sinc;
    config.aligner_crossfade_frames = app_config->voice_aligner_crossfade_frames;
    config.processor.bypass_stages = app_config->voice_bypass_stages;
    if (app_config->voice_mode == CORE_APP_VOICE_DEVICE) {
        config.reopen_interval_ms = 100u;
        config.max_reopen_failures = 50u;
        config.capture_device_name = app_config->voice_capture_device_name;
    }
    const BreakRuntimeError result = core_app_voice_create(&config, out);
    if (result == BREAK_RUNTIME_OK && app_config->voice_mode == CORE_APP_VOICE_DEVICE &&
        !app_config->voice_null_capture &&
        strcmp(core_app_voice_capture_backend(*out), "Null") == 0) {
        core_app_voice_destroy(*out);
        *out = NULL;
        return BREAK_RUNTIME_UNAVAILABLE;
    }
    return result;
}
