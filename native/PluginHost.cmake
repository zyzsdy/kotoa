# SPDX-License-Identifier: AGPL-3.0-only
# Use the open FST headers only, without building the sample hosts or plug-ins.
set(fst_tag "v0.177.0")
set(fst_hash "aea03a363847abae5ed6966dcc4a83019b32415117220dcfe7f61722d1a34067")
set(fst_url "https://git.iem.at/zmoelnig/FST/-/archive/${fst_tag}/FST-${fst_tag}.zip")
kotoa_archive(FST "${fst_tag}" "${fst_url}" "${fst_hash}" fst_archive)
FetchContent_Declare(fst URL "${fst_archive}" URL_HASH "SHA256=${fst_hash}"
    TIMEOUT 150 INACTIVITY_TIMEOUT 30 SOURCE_SUBDIR fst)
FetchContent_MakeAvailable(fst)
set(fst_include "${CMAKE_CURRENT_BINARY_DIR}/fst-include")
set(fst_dest "${fst_include}/pluginterfaces/vst2.x")
foreach(header IN ITEMS aeffect.h aeffectx.h)
    configure_file("${fst_SOURCE_DIR}/fst/${header}" "${fst_dest}/${header}" COPYONLY)
endforeach()

# Adapt the generated copy only. Reject unexpected upstream changes rather
# than silently compiling a different binary layout into the host.
file(READ "${fst_SOURCE_DIR}/fst/fst.h" fst_header)
function(fst_replace old new)
    string(FIND "${fst_header}" "${old}" index)
    if(index EQUAL -1)
        message(FATAL_ERROR "Unexpected FST header. Check the JUCE adapter for ${old}")
    endif()
    string(REPLACE "${old}" "${new}" patched "${fst_header}")
    set(fst_header "${patched}" PARENT_SCOPE)
endfunction()

# JUCE allocates MidiKeyName on the stack and counts eight inline speakers
# in VstSpeakerConfigurationHolder::allocate. FST uses flexible arrays.
fst_replace("char keyName[];" "char keyName[kVstMaxNameLen]; int reserved[2];")
fst_replace("speakers[];" "speakers[8];")
fst_replace("events[];" "events[2];")
# Reserve the full channel record written by legacy plug-ins and supply
# pin flags / host callbacks left as placeholders in FST 0.177.
# See https://github.com/RustAudio/vst-rs/tree/master/src (api, host, plugin).
fst_replace("char shortLabel[8];" "char shortLabel[8]; char reserved[48];")
fst_replace("FST_FLAG_UNKNOWN(PinIsActive)" "FST_FLAG(PinIsActive, 0)")
fst_replace("FST_FLAG_UNKNOWN(PinIsStereo)" "FST_FLAG(PinIsStereo, 1)")
fst_replace("FST_FLAG_UNKNOWN(PinUseSpeaker)" "FST_FLAG(PinUseSpeaker, 2)")
fst_replace("FST_HOST_OPCODE_UNKNOWN(Idle)" "FST_HOST_OPCODE(Idle, 3)")
fst_replace("FST_HOST_OPCODE_UNKNOWN(PinConnected)" "FST_HOST_OPCODE(PinConnected, 4)")
fst_replace("FST_HOST_OPCODE_UNKNOWN(IOChanged)" "FST_HOST_OPCODE(IOChanged, 13)")
fst_replace("FST_HOST_OPCODE_UNKNOWN(GetAutomationState)" "FST_HOST_OPCODE(GetAutomationState, 24)")
fst_replace("FST_EFFECT_OPCODE_UNKNOWN(SetBypass)" "FST_EFFECT_OPCODE(SetBypass, 44)")
fst_replace("FST_EFFECT_OPCODE_UNKNOWN(BeginSetProgram)" "FST_EFFECT_OPCODE(BeginSetProgram, 67)")
fst_replace("FST_EFFECT_OPCODE_UNKNOWN(EndSetProgram)" "FST_EFFECT_OPCODE(EndSetProgram, 68)")
# Place the timecode fields before the clock and flags, as in vst-rs TimeInfo.
fst_replace("int FST_UNKNOWN(currentBar), FST_UNKNOWN(magic);" "int smpteOffset, smpteFrameRate;")
fst_replace("FST_UNKNOWN(int) smpteFrameRate; /* int32 // ? */" "")
fst_replace("FST_UNKNOWN(int) smpteOffset; /* int32 // ? */" "")
file(CONFIGURE OUTPUT "${fst_dest}/fst.h"
    CONTENT "/* Modified for Kotoa on 2026-12-29. See native/PluginHost.cmake. */\n${fst_header}" @ONLY)

# JUCE 9.0.7 compiles this implementation into both the headless and GUI
# modules. A file-local shell ID can be written in one TU and read by the
# callback in the other, causing every requested class to resolve to the
# shell itself on MSVC. Give the constructor and callback one shared ID.
set(vst_impl "juce_audio_processors_headless/format_types/juce_VSTPluginFormatImpl.h")
file(READ "${juce_SOURCE_DIR}/modules/${vst_impl}" juce_vst)
string(REPLACE "static int shellUIDToCreate = 0;"
    "} // anonymous namespace\ninline int shellUIDToCreate = 0;\nnamespace {"
    juce_vst_shared "${juce_vst}")
if(juce_vst_shared STREQUAL juce_vst)
    message(FATAL_ERROR "Recheck JUCE's VST2 shell ID handling before updating the adapter.")
endif()
# The legacy accumulating process() path already reserves a maximum-size
# buffer in prepareToPlay. Reuse it as 44.1 kHz blocks alternate 220/221.
string(REPLACE "outOfPlaceBuffer.setSize (vstEffect->numOutputs, sampleFrames);"
    "outOfPlaceBuffer.setSize (vstEffect->numOutputs, sampleFrames, false, false, true);"
    juce_vst_host "${juce_vst_shared}")
if(juce_vst_host STREQUAL juce_vst_shared)
    message(FATAL_ERROR "Recheck JUCE's VST2 scratch buffer before updating the adapter.")
endif()
file(CONFIGURE OUTPUT "${fst_include}/${vst_impl}"
    CONTENT "/* Modified for Kotoa on 2026-12-29. See native/PluginHost.cmake. */\n${juce_vst_host}" @ONLY)

# For VST3 modules without moduleinfo.json JUCE normally initialises every
# class to count its pins, including instruments. A missing sample library
# can then block all effects in the same factory. Use the class metadata
# first, as in JUCE's fast path. Kotoa probes the actual buses of inserts
# in Plugins::probe. No other part of plug-in creation changes.
set(vst3_impl "juce_audio_processors_headless/format_types/juce_VST3PluginFormatImpl.h")
file(READ "${juce_SOURCE_DIR}/modules/${vst3_impl}" juce_vst3)
string(FIND "${juce_vst3}" "            {\n                VSTComSmartPtr<Vst::IComponent> component;" begin)
string(FIND "${juce_vst3}" "            if (araMainFactoryClassNames.find (name)" end)
if(begin LESS 0 OR end LESS_EQUAL begin)
    message(FATAL_ERROR "Recheck JUCE's VST3 discovery before updating the adapter.")
endif()
string(SUBSTRING "${juce_vst3}" 0 ${begin} before)
string(SUBSTRING "${juce_vst3}" ${end} -1 after)
file(CONFIGURE OUTPUT "${fst_include}/${vst3_impl}" CONTENT
    "/* Modified for Kotoa on 2026-12-29. See native/PluginHost.cmake. */
${before}            createPluginDescription (desc, file, companyName, name, info, info2.get(), infoW.get(), 0, 0);

${after}" @ONLY)
