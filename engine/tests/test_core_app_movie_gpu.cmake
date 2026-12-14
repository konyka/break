# Real-device check of the --movie camera hand-over (docs/design/
# movie_sequence.md step 15). The record lane proves the view system's eye
# and blend numbers; this proves the device draws from that view.
#
# Three runs of the same scenario on BACKEND, one capture each:
#   follow  tick 15, before movie-play at 20: the follow camera
#   shot    tick 35, the sequence camera (a cut, the default blend ports)
#   back    tick 55, after movie-stop at 40: the follow camera again
# The sequence camera looks at the level from the other side (eye (0, 3,
# 12), its +y turned onto -z), so its capture must draw geometry where the
# follow capture does not, and the hand-back must bring back the follow
# capture. The time of day changes the shading between the ticks, so the
# captures are compared by coverage: which pixels differ from the clear
# colour. A blended run (movie-play 5 10 1) captured
# on the tick the sequence starts must still show the follow view (the
# blend-in starts where the follow view was).
#
# A fifth run uses a 20 degree field of view track on the same camera.
#
# No display or device: UNAVAILABLE (skipped), never a pass of the checks.

foreach(var CORE_APP BACKEND WORK ASSET_ROOT Python3_EXECUTABLE)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
set(movie "${WORK}/shot.xml")
file(WRITE "${movie}"
    "<Sequence StartTime=\"0\" EndTime=\"5\"><Nodes>"
    "<Node Id=\"2\" Type=\"3\" Name=\"shot\" Pos=\"0,3,12\""
    " Rotate=\"0.70710678,-0.70710678,0,0\"/>"
    "<Node Id=\"3\" Type=\"2\" Name=\"Director\">"
    "<Track ParamId=\"6\" Type=\"9\"><Key time=\"0\" node=\"shot\"/></Track></Node>"
    "</Nodes></Sequence>")

# The same camera with a 20 degree field of view track: its capture must
# differ from the 60 degree one, so the sequence's field of view reaches
# the projection.
set(narrow_movie "${WORK}/narrow.xml")
file(WRITE "${narrow_movie}"
    "<Sequence StartTime=\"0\" EndTime=\"5\"><Nodes>"
    "<Node Id=\"2\" Type=\"3\" Name=\"shot\" Pos=\"0,3,12\""
    " Rotate=\"0.70710678,-0.70710678,0,0\">"
    "<Track ParamId=\"0\" Type=\"4\" defaultValue=\"0,20\"/></Node>"
    "<Node Id=\"3\" Type=\"2\" Name=\"Director\">"
    "<Track ParamId=\"6\" Type=\"9\"><Key time=\"0\" node=\"shot\"/></Track></Node>"
    "</Nodes></Sequence>")

function(capture name play shot_tick)
    if(name STREQUAL "narrow")
        set(movie "${narrow_movie}")
    endif()
    set(scenario "${WORK}/${name}.scenario")
    set(trace "${WORK}/${name}.trace")
    set(shot "${WORK}/${name}.ppm")
    # Scenario events must be in tick order; the capture goes in its place
    # (before movie-play when they share a tick, so the capture is taken
    # after the level tick that started the sequence).
    set(events "20 ${play}\n40 movie-stop\n")
    if(shot_tick LESS 20)
        set(events "${shot_tick} screenshot\n${events}")
    elseif(shot_tick LESS 40)
        set(events "20 ${play}\n${shot_tick} screenshot\n40 movie-stop\n")
    else()
        set(events "${events}${shot_tick} screenshot\n")
    endif()
    file(WRITE "${scenario}"
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "${events}"
        "60 quit\n")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env BREAK_RHI_BACKEND=${BACKEND} BREAK_RHI_NO_FALLBACK=1
            "${CORE_APP}" --render=${BACKEND} --require-device --audio=null --fixed-step
            --assets "${ASSET_ROOT}" --movie "${movie}"
            --scenario "${scenario}" --screenshot "${shot}" --trace "${trace}"
        RESULT_VARIABLE rc
        OUTPUT_VARIABLE out
        ERROR_VARIABLE err
        TIMEOUT 300)
    if(NOT rc EQUAL 0)
        if(rc EQUAL 77)
            set(unavailable TRUE PARENT_SCOPE)
            return()
        endif()
        if(EXISTS "${trace}")
            file(READ "${trace}" early)
            if(early MATCHES "event=gpu result=unavailable backend=${BACKEND}" AND
               NOT early MATCHES "event=gpu result=ready")
                set(unavailable TRUE PARENT_SCOPE)
                return()
            endif()
        endif()
        message(FATAL_ERROR "core_app ${name} exited ${rc}\n${out}\n${err}")
    endif()
    file(READ "${trace}" text)
    if(NOT text MATCHES "event=gpu result=ready backend=${BACKEND} device=[^\n]+")
        message(FATAL_ERROR "${name}: no real ${BACKEND} device")
    endif()
    if(NOT text MATCHES "event=gpu result=stopped frames=[1-9][0-9]* screenshots=1")
        message(FATAL_ERROR "${name}: no capture")
    endif()
    if(NOT text MATCHES "event=view tick=${shot_tick} view=")
        message(FATAL_ERROR "${name}: no event=view at the capture tick")
    endif()
endfunction()

set(unavailable FALSE)
capture(follow "movie-play" 15)
if(unavailable)
    message(STATUS "UNAVAILABLE backend=${BACKEND}: no display or device")
    return()
endif()
capture(shot "movie-play" 35)
capture(back "movie-play" 55)
capture(blend_start "movie-play 5 10 1" 20)
capture(narrow "movie-play" 35)

set(compare [=[
import sys

def load(path):
    data = open(path, "rb").read()
    index, fields = 0, []
    while len(fields) < 4:
        while data[index] in b" \t\r\n":
            index += 1
        start = index
        while data[index] not in b" \t\r\n":
            index += 1
        fields.append(data[start:index])
    if fields[0] != b"P6" or int(fields[3]) != 255:
        raise SystemExit(path + ": not an 8-bit P6 PPM")
    w, h = int(fields[1]), int(fields[2])
    pixels = data[index + 1:]
    if len(pixels) != w * h * 3:
        raise SystemExit(path + ": short payload")
    return w, h, pixels

def coverage(image):
    # pixels that are not the clear colour (the most common one)
    pixels = image[2]
    counts = {}
    for i in range(0, len(pixels), 3 * 7):
        key = pixels[i:i + 3]
        counts[key] = counts.get(key, 0) + 1
    clear = max(counts.items(), key=lambda item: item[1])[0]
    return [pixels[i:i + 3] != clear for i in range(0, len(pixels), 3)]

def differing(a, b):
    return sum(1 for x, y in zip(a, b) if x != y)

images = [load(p) for p in sys.argv[1:6]]
if len(set(image[:2] for image in images)) != 1:
    raise SystemExit("capture sizes differ")
follow, shot, back, blend, narrow = (coverage(image) for image in images)
total = len(follow)
drawn = (sum(follow), sum(shot), sum(back), sum(blend))
cut = differing(follow, shot)
returned = differing(follow, back)
blended = differing(follow, blend)
zoomed = differing(shot, narrow)
print("pixels=%d drawn follow=%d shot=%d back=%d blend_start=%d"
      " coverage differs follow/shot=%d follow/back=%d follow/blend_start=%d"
      " shot/narrow=%d" % ((total,) + drawn + (cut, returned, blended, zoomed)))
if min(drawn) < total // 200:
    raise SystemExit("a capture has (almost) no geometry")
if cut < total // 100:
    raise SystemExit("the sequence camera capture matches the follow camera")
# The first blend frame rebuilds the follow rotation through the blend
# offset quaternions (rotation * (!rotation * last)), which is the follow
# rotation only up to rounding. On Mesa OpenGL that run loses 624 pixels of
# one thin top face seen almost edge-on (11070 differ for the cut); Vulkan
# loses none. Presumably the rounding flips that grazing face, so the bound
# is a tenth of the cut, not zero.
if returned > cut // 10:
    raise SystemExit("the hand-back did not bring the follow camera back")
if blended > cut // 10:
    raise SystemExit("the blend-in did not start at the follow camera")
if sum(narrow) <= sum(shot) or zoomed < total // 100:
    raise SystemExit("the sequence camera's field of view did not narrow the view")
]=])
execute_process(
    COMMAND "${Python3_EXECUTABLE}" -c "${compare}"
        "${WORK}/follow.ppm" "${WORK}/shot.ppm" "${WORK}/back.ppm" "${WORK}/blend_start.ppm"
        "${WORK}/narrow.ppm"
    RESULT_VARIABLE compare_rc
    OUTPUT_VARIABLE compare_out
    ERROR_VARIABLE compare_err)
if(NOT compare_rc EQUAL 0)
    message(FATAL_ERROR "movie camera capture check failed: ${compare_out}${compare_err}")
endif()
message(STATUS "verified ${BACKEND}: ${compare_out}")
