#pragma once

#include "core_app.h"
#include "core_app_voice.h"

BreakRuntimeError core_app_remote_capture_create(const CoreAppConfig *app_config,
                                                 AudioSystem *reference,
                                                 CoreAppVoice **out);
