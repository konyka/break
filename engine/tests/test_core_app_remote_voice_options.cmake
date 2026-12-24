foreach(var CORE_APP WORK_DIR TLS_CERT)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
set(common_args
    --network --connect 127.0.0.1:1 --world-replication
    --client-ca "${TLS_CERT}" --psk-env CORE_APP_TEST_PSK
    --trace "${WORK_DIR}/options.trace" --voice-relay)
execute_process(COMMAND "${CORE_APP}" ${common_args} --audio=record
    RESULT_VARIABLE record_rc OUTPUT_VARIABLE record_out ERROR_VARIABLE record_err
    TIMEOUT 20)
execute_process(COMMAND "${CORE_APP}" ${common_args}
    --audio=device --audio-device=break-no-such-output
    RESULT_VARIABLE device_rc OUTPUT_VARIABLE device_out ERROR_VARIABLE device_err
    TIMEOUT 20)
execute_process(COMMAND "${CORE_APP}" ${common_args}
    --audio=device "--audio-device=NULL Playback Device"
    RESULT_VARIABLE null_rc OUTPUT_VARIABLE null_out ERROR_VARIABLE null_err
    TIMEOUT 20)
execute_process(COMMAND "${CORE_APP}"
    --network --connect 127.0.0.1:1 --world-replication
    --client-ca "${TLS_CERT}" --psk-env CORE_APP_TEST_PSK
    --trace "${WORK_DIR}/options.trace" --audio=null --voice=fake
    RESULT_VARIABLE upload_rc OUTPUT_VARIABLE upload_out ERROR_VARIABLE upload_err
    TIMEOUT 20)
unset(ENV{CORE_APP_TEST_PSK})
if(NOT record_rc EQUAL 2)
    message(FATAL_ERROR "voice_options: record rc=${record_rc}\n${record_out}\n${record_err}")
endif()
string(FIND "${record_err}" "--voice-relay requires --audio=null|device for remote playback" record_at)
if(record_at LESS 0)
    message(FATAL_ERROR "voice_options: wrong record rejection\n${record_out}\n${record_err}")
endif()
if(NOT device_rc EQUAL 2)
    message(FATAL_ERROR "voice_options: device rc=${device_rc}\n${device_out}\n${device_err}")
endif()
string(FIND "${device_err}" "remote voice playback device" device_at)
if(device_at LESS 0)
    message(FATAL_ERROR "voice_options: wrong device rejection\n${device_out}\n${device_err}")
endif()
if(NOT null_rc EQUAL 2)
    message(FATAL_ERROR "voice_options: null backend rc=${null_rc}\n${null_out}\n${null_err}")
endif()
if(NOT upload_rc EQUAL 2)
    message(FATAL_ERROR "voice_options: fake upload without relay rc=${upload_rc}\n${upload_out}\n${upload_err}")
endif()
string(FIND "${upload_err}" "--voice=fake|device requires --voice-relay for remote upload" upload_at)
if(upload_at LESS 0)
    message(FATAL_ERROR "voice_options: fake upload without relay was not rejected explicitly\n${upload_out}\n${upload_err}")
endif()
string(FIND "${null_err}" "remote voice playback device unavailable" null_at)
if(null_at LESS 0)
    message(FATAL_ERROR "voice_options: null backend was accepted\n${null_out}\n${null_err}")
endif()
message(STATUS "remote voice playback rejects record mode and unavailable devices before connecting")
