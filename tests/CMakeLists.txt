# Copyright (c) 2026 Herman van Hazendonk <github.com@herrie.org>
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# SPDX-License-Identifier: Apache-2.0

# Unit tests for the parts of audiod that stand on their own: the
# Bluetooth manager's bookkeeping (btState), what it takes from a device
# report of bluetooth2 (btDeviceList) and which headsets to connect
# A2DP to again after PulseAudio went (a2dpRestore), and the call state the legacy
# manager routes and pauses media by (callState), and whether something is
# ringing (ringState), when to reconnect to PulseAudio (paReconnect),
# when a video call goes on the loudspeaker (videoSpeaker),
# which output a volume request moves (volumeTarget), when an alert lowers
# the music (duckPolicy), which classes a call mutes (callMediaMute), what
# a WAV file's header says about the sound
# playSound plays (wavHeader), stopping on SIGTERM within a deadline
# (shutdownGuard), which output the audio goes to (outputChoice), what is
# sent to PulseAudio again after it restarted: the cards (cardTable) and
# the outputs' volumes and mutes (pulseReplay), and what a message to
# module-palm-policy holds (pulseMessage), whether a call belongs on a
# hands-free headset (btCall) and whether one connecting during a call
# takes it (headsetTakesCall) and what a request to change that asks for
# (settingsRequest), what the Palm-era methods' payloads must hold
# (legacyRequest), reading a request's parameters (messageUtils), what the
# Palm-era view takes from the master volume's replies (masterStatus), the
# in-call volume per route (callVolume) and on the earpiece through the
# codec's own gain (callGain), oFono's hands-free audio agent against a
# private bus (hfpAgent), stream classes the router sends elsewhere than
# the rest while an output is in use (classRoute), and the sink a USB
# headset rings on together with the loudspeaker (usbRing), the ringtones
# staying on the loudspeaker with a Bluetooth headset (btRing), a VoIP call
# played under the master volume rather than through it (voipRoute), and
# audiod's vote on suspending (suspendVoter), and a mainline phone's call
# routing through its card's UCM profile (ucmRoute), and which SIM a
# cellular call is on and the call profile that goes with it (callModems),
# followed from oFono on a private bus (modemCallWatcher), and the one socket
# to module-palm-policy against a socket of the test's own (pulseSocket) and
# when the connection through the Pulse API is tried again (connectRetry),
# and which system sounds are in PulseAudio's sample cache (sampleCache).

find_package(GTest REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(TEST_GIO REQUIRED gio-2.0 gio-unix-2.0)

add_executable(audiod-tests
    ${CMAKE_SOURCE_DIR}/src/modules/bluetoothManager/btState.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/bluetoothManager/btDeviceList.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/bluetoothManager/a2dpRestore.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/callState.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/ringState.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/paReconnect.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/videoSpeaker.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/masterVolumeManager/volumeTarget.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/masterVolumeManager/pulseReplay.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/audioPolicyManager/duckPolicy.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/audioPolicyManager/callMediaMute.cpp
    ${CMAKE_SOURCE_DIR}/src/wavHeader.cpp
    ${CMAKE_SOURCE_DIR}/src/shutdownGuard.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/audioRouter/outputChoice.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/btCall.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/hfpAgent.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/callModems.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/modemCallWatcher.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/usbRing.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/btRing.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/voipRoute.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/audioRouter/classRoute.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/settingsRequest.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/legacyRequest.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/masterStatus.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/callVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/callGain.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/suspendVoter.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager/ucmRoute.cpp
    ${CMAKE_SOURCE_DIR}/src/pulseSocket.cpp
    ${CMAKE_SOURCE_DIR}/src/connectRetry.cpp
    ${CMAKE_SOURCE_DIR}/src/sampleCache.cpp
    test_btstate.cpp
    test_btdevicelist.cpp
    test_a2dprestore.cpp
    test_callstate.cpp
    test_ringstate.cpp
    test_pareconnect.cpp
    test_videospeaker.cpp
    test_volumetarget.cpp
    test_duckpolicy.cpp
    test_callmediamute.cpp
    test_wavheader.cpp
    test_shutdownguard.cpp
    test_cardtable.cpp
    test_pulsereplay.cpp
    test_pulsemessage.cpp
    test_outputchoice.cpp
    test_btcall.cpp
    test_hfpagent.cpp
    test_callmodems.cpp
    test_modemcallwatcher.cpp
    test_classroute.cpp
    test_usbring.cpp
    test_btring.cpp
    test_voiproute.cpp
    test_headsettakescall.cpp
    test_settingsrequest.cpp
    test_legacyrequest.cpp
    test_masterstatus.cpp
    test_messageutils.cpp
    test_callvolume.cpp
    test_callgain.cpp
    test_suspendvoter.cpp
    test_ucmroute.cpp
    test_pulsesocket.cpp
    test_connectretry.cpp
    test_samplecache.cpp)
target_include_directories(audiod-tests PRIVATE
    ${CMAKE_SOURCE_DIR}/src/modules/bluetoothManager
    ${CMAKE_SOURCE_DIR}/src/modules/palmLegacyManager
    ${CMAKE_SOURCE_DIR}/src/modules/masterVolumeManager
    ${CMAKE_SOURCE_DIR}/src/modules/audioPolicyManager
    ${CMAKE_SOURCE_DIR}/src/modules/deviceManager
    ${CMAKE_SOURCE_DIR}/src/modules/audioRouter
    ${CMAKE_SOURCE_DIR}/include
    ${TEST_GIO_INCLUDE_DIRS})
target_compile_options(audiod-tests PRIVATE -Wall -Wextra)
target_link_libraries(audiod-tests GTest::gtest GTest::gtest_main ${TEST_GIO_LDFLAGS}
    ${LIBPBNJSON_LDFLAGS} ${PBNJSON_C_LDFLAGS} pthread)
add_test(NAME audiod-tests COMMAND audiod-tests)

# PulseAudioMixer and PulseAudioLink themselves, with the socket of
# module-palm-policy and a PulseAudio that cannot be reached played by the
# test (pulseMixer). Apart from audiod-tests, as these need what audiod is
# built with: libpulse, PmLogLib and luna-service2.
add_executable(audiod-mixer-tests
    ${CMAKE_SOURCE_DIR}/src/PulseAudioMixer.cpp
    ${CMAKE_SOURCE_DIR}/src/PulseAudioLink.cpp
    ${CMAKE_SOURCE_DIR}/src/pulseSocket.cpp
    ${CMAKE_SOURCE_DIR}/src/connectRetry.cpp
    ${CMAKE_SOURCE_DIR}/src/sampleCache.cpp
    ${CMAKE_SOURCE_DIR}/src/log.cpp
    ${CMAKE_SOURCE_DIR}/src/utils.cpp
    ${CMAKE_SOURCE_DIR}/src/messageUtils.cpp
    ${CMAKE_SOURCE_DIR}/src/wavHeader.cpp
    ${CMAKE_SOURCE_DIR}/src/modules/audioPolicyManager/duckPolicy.cpp
    ${CMAKE_SOURCE_DIR}/utils/ConstString.cpp
    test_pulsemixer.cpp)
target_include_directories(audiod-mixer-tests PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${TEST_GIO_INCLUDE_DIRS})
target_link_libraries(audiod-mixer-tests GTest::gtest GTest::gtest_main ${TEST_GIO_LDFLAGS}
    ${GLIB2_LDFLAGS} ${LUNASERVICE_LDFLAGS} ${PMLOGLIB_LDFLAGS} ${LIBPBNJSON_LDFLAGS}
    ${PBNJSON_C_LDFLAGS} ${PULSE_LDFLAGS} ${PULSE_SIMPLE_LDFLAGS} pthread)
add_test(NAME audiod-mixer-tests COMMAND audiod-mixer-tests)
