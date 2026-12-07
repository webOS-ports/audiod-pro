// Copyright (c) 2026 Herman van Hazendonk <github.com@herrie.org>
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//
// SPDX-License-Identifier: Apache-2.0

#include <gtest/gtest.h>

#include <algorithm>
#include <map>

#include "ucmRoute.h"

// A mainline phone's call routing through its card's UCM profile: the
// "Voice Call" verb for a carrier call, HiFi otherwise, and the route's
// output and microphone in it.

namespace {

using UcmRoute::Output;

// The PinePhone Pro's profile (alsa-ucm-conf, Rockchip/rk3399/PinePhonePro):
// both verbs offer the same five devices.
const std::vector<std::string> PPP_DEVICES = {
    "Earpiece", "Speaker", "Headphones", "Mic", "Headset"};

bool has(const std::vector<std::string> &list, const std::string &item)
{
    return std::find(list.begin(), list.end(), item) != list.end();
}

/*
 * alsa-lib's use case manager as far as UcmRouter relies on it: setting a
 * verb disables every device, and an output is refused while another output
 * is on, as the profile's ConflictingDevice lists make it.
 */
class FakeUcm : public UcmBackend
{
public:
    struct State
    {
        std::vector<std::string> verbs = {"HiFi", "Voice Call"};
        std::map<std::string, std::vector<std::string>> devices = {
            {"HiFi", PPP_DEVICES}, {"Voice Call", PPP_DEVICES}};
        std::string verb;
        std::vector<std::string> enabled;
        std::vector<std::string> log;
        std::string failOn;
        // The PinePhone Pro's PlaybackVolume per output, as its profile names them.
        std::map<std::string, std::string> volumes = {
            {"Earpiece", "Speaker Playback Volume"}, {"Speaker", "HP Playback Volume"},
            {"Headphones", "HP Playback Volume"}};
        std::map<std::string, double> gains;
    };

    explicit FakeUcm(State &state) : s(state) {}

    std::vector<std::string> verbs() override { return s.verbs; }
    std::vector<std::string> devices(const std::string &verb) override
    {
        auto it = s.devices.find(verb);
        return it == s.devices.end() ? std::vector<std::string>() : it->second;
    }
    std::string verb() override { return s.verb; }
    std::vector<std::string> enabledDevices() override { return s.enabled; }

    bool setVerb(const std::string &verb) override
    {
        s.log.push_back("verb " + verb);
        if (s.failOn == "verb " + verb || !has(s.verbs, verb))
            return false;
        s.verb = verb;
        s.enabled.clear();
        return true;
    }

    bool enableDevice(const std::string &device) override
    {
        s.log.push_back("enable " + device);
        if (s.failOn == "enable " + device || s.verb.empty())
            return false;
        static const std::vector<std::string> outputs = {"Earpiece", "Speaker", "Headphones"};
        if (has(outputs, device) &&
            std::any_of(s.enabled.begin(), s.enabled.end(),
                        [](const std::string &on) { return has(outputs, on); }))
            return false;
        s.enabled.push_back(device);
        return true;
    }

    bool disableDevice(const std::string &device) override
    {
        s.log.push_back("disable " + device);
        if (s.failOn == "disable " + device)
            return false;
        s.enabled.erase(std::remove(s.enabled.begin(), s.enabled.end(), device), s.enabled.end());
        return true;
    }

    std::string playbackVolume(const std::string &device) override
    {
        auto it = s.volumes.find(device);
        return it == s.volumes.end() ? std::string() : it->second;
    }

    bool setVolumeDb(const std::string &control, double gain) override
    {
        s.log.push_back("volume " + control);
        if (s.failOn == "volume " + control)
            return false;
        s.gains[control] = gain;
        return true;
    }

private:
    State &s;
};

UcmRouter router(FakeUcm::State &state)
{
    return UcmRouter(std::unique_ptr<UcmBackend>(new FakeUcm(state)));
}

TEST(UcmRoute, OnlyAProfileWithBothVerbsIsDriven)
{
    EXPECT_TRUE(UcmRoute::managed({"HiFi", "Voice Call"}));
    EXPECT_TRUE(UcmRoute::managed({"Voice Call", "HiFi", "Record"}));
    // The PineTab2 has no modem: HiFi alone is left as it is.
    EXPECT_FALSE(UcmRoute::managed({"HiFi"}));
    EXPECT_FALSE(UcmRoute::managed({"Voice Call"}));
    EXPECT_FALSE(UcmRoute::managed({}));
}

TEST(UcmRoute, ACarrierCallIsOnTheVoiceCallVerb)
{
    const std::vector<std::string> verbs = {"HiFi", "Voice Call"};
    EXPECT_EQ(UcmRoute::verbFor(eCallMode_Carrier, verbs), "Voice Call");
    // The host plays a VoIP call: the modem's PCM stays out of it.
    EXPECT_EQ(UcmRoute::verbFor(eCallMode_Voip, verbs), "HiFi");
    EXPECT_EQ(UcmRoute::verbFor(eCallMode_None, verbs), "HiFi");
    EXPECT_EQ(UcmRoute::verbFor(eCallMode_Carrier, {"HiFi"}), "HiFi");
}

TEST(UcmRoute, TheRoutePicksTheOutputAndMicrophone)
{
    using D = std::vector<std::string>;
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Carrier, Output::Earpiece, false, false, PPP_DEVICES),
              (D{"Earpiece", "Mic"}));
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Voip, Output::Speaker, false, false, PPP_DEVICES),
              (D{"Speaker", "Mic"}));
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Voip, Output::Headphones, false, false, PPP_DEVICES),
              (D{"Headphones", "Mic"}));
    // A plug with a microphone takes over from the phone's.
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Carrier, Output::Headphones, true, false, PPP_DEVICES),
              (D{"Headphones", "Headset"}));
    // ... and only with the plug: a headset microphone with the earpiece is
    // not a route audiod has.
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Carrier, Output::Earpiece, true, false, PPP_DEVICES),
              (D{"Earpiece", "Mic"}));
}

TEST(UcmRoute, OutsideACallTheEarpieceIsNotUsed)
{
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_None, Output::Earpiece, false, false, PPP_DEVICES),
              (std::vector<std::string>{"Speaker", "Mic"}));
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_None, Output::Headphones, false, false, PPP_DEVICES),
              (std::vector<std::string>{"Headphones", "Mic"}));
}

TEST(UcmRoute, AMissingDeviceFallsBackToTheLoudspeaker)
{
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Carrier, Output::Earpiece, false, false, {"Speaker", "Mic"}),
              (std::vector<std::string>{"Speaker", "Mic"}));
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Carrier, Output::Headphones, true, false, {"Speaker"}),
              (std::vector<std::string>{"Speaker"}));
    EXPECT_TRUE(UcmRoute::devicesFor(eCallMode_Voip, Output::Earpiece, false, false, {}).empty());
}

TEST(UcmRoute, TheNexus4sMicrophoneIsItsHandset)
{
    // apq8064-tabla-snd-card: no "Mic", the built-in microphone is "Handset".
    const std::vector<std::string> mako = {"Earpiece", "Speaker", "Headphones", "Headset", "Handset"};
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Carrier, Output::Earpiece, false, false, mako),
              (std::vector<std::string>{"Earpiece", "Handset"}));
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Carrier, Output::Headphones, true, false, mako),
              (std::vector<std::string>{"Headphones", "Headset"}));
    // "Mic" wins where a profile has both.
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Voip, Output::Speaker, false, false, {"Speaker", "Handset", "Mic"}),
              (std::vector<std::string>{"Speaker", "Mic"}));
}

TEST(UcmRoute, AMutedCallHasNoMicrophone)
{
    using D = std::vector<std::string>;
    // A carrier call's microphone goes to the modem, past PulseAudio.
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Carrier, Output::Earpiece, false, true, PPP_DEVICES),
              (D{"Earpiece"}));
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Voip, Output::Speaker, false, true, PPP_DEVICES),
              (D{"Speaker"}));
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_Carrier, Output::Headphones, true, true, PPP_DEVICES),
              (D{"Headphones"}));
    // Outside a call a leftover mute takes nothing away.
    EXPECT_EQ(UcmRoute::devicesFor(eCallMode_None, Output::Speaker, false, true, PPP_DEVICES),
              (D{"Speaker", "Mic"}));
}

TEST(UcmRouter, MutingACallDisablesTheMicrophoneOnly)
{
    FakeUcm::State s;
    UcmRouter r = router(s);
    ASSERT_TRUE(r.apply(eCallMode_Carrier, Output::Earpiece, false, false));

    s.log.clear();
    EXPECT_TRUE(r.apply(eCallMode_Carrier, Output::Earpiece, false, true));
    EXPECT_EQ(s.log, (std::vector<std::string>{"disable Mic"}));
    EXPECT_EQ(s.verb, "Voice Call");

    s.log.clear();
    EXPECT_TRUE(r.apply(eCallMode_Carrier, Output::Earpiece, false, false));
    EXPECT_EQ(s.log, (std::vector<std::string>{"enable Mic"}));
}

TEST(UcmRouter, StartupSetsHiFiOnTheLoudspeaker)
{
    FakeUcm::State s;
    UcmRouter r = router(s);
    EXPECT_TRUE(r.apply(eCallMode_None, Output::Speaker, false, false));
    EXPECT_EQ(s.verb, "HiFi");
    EXPECT_EQ(s.enabled, (std::vector<std::string>{"Speaker", "Mic"}));
    EXPECT_EQ(s.log, (std::vector<std::string>{"verb HiFi", "enable Speaker", "enable Mic"}));
}

TEST(UcmRouter, ACarrierCallAndBack)
{
    FakeUcm::State s;
    UcmRouter r = router(s);
    ASSERT_TRUE(r.apply(eCallMode_None, Output::Speaker, false, false));

    s.log.clear();
    EXPECT_TRUE(r.apply(eCallMode_Carrier, Output::Earpiece, false, false));
    EXPECT_EQ(s.verb, "Voice Call");
    EXPECT_EQ(s.enabled, (std::vector<std::string>{"Earpiece", "Mic"}));
    EXPECT_EQ(s.log, (std::vector<std::string>{"verb Voice Call", "enable Earpiece", "enable Mic"}));

    EXPECT_TRUE(r.apply(eCallMode_None, Output::Speaker, false, false));
    EXPECT_EQ(s.verb, "HiFi");
    EXPECT_EQ(s.enabled, (std::vector<std::string>{"Speaker", "Mic"}));
}

TEST(UcmRouter, SpeakerphoneSwapsTheOutputOnly)
{
    FakeUcm::State s;
    UcmRouter r = router(s);
    ASSERT_TRUE(r.apply(eCallMode_Voip, Output::Earpiece, false, false));

    s.log.clear();
    EXPECT_TRUE(r.apply(eCallMode_Voip, Output::Speaker, false, false));
    // The earpiece goes before the speaker comes: they conflict.
    EXPECT_EQ(s.log, (std::vector<std::string>{"disable Earpiece", "enable Speaker"}));
    EXPECT_EQ(s.verb, "HiFi");
    EXPECT_TRUE(has(s.enabled, "Speaker"));
    EXPECT_TRUE(has(s.enabled, "Mic"));
    EXPECT_FALSE(has(s.enabled, "Earpiece"));
}

TEST(UcmRouter, NothingChangesNothingIsTouched)
{
    FakeUcm::State s;
    UcmRouter r = router(s);
    ASSERT_TRUE(r.apply(eCallMode_Carrier, Output::Earpiece, false, false));

    s.log.clear();
    EXPECT_TRUE(r.apply(eCallMode_Carrier, Output::Earpiece, false, false));
    EXPECT_TRUE(s.log.empty());
}

TEST(UcmRouter, AFailedVerbLeavesTheDevicesAlone)
{
    FakeUcm::State s;
    UcmRouter r = router(s);
    ASSERT_TRUE(r.apply(eCallMode_None, Output::Speaker, false, false));

    s.failOn = "verb Voice Call";
    s.log.clear();
    EXPECT_FALSE(r.apply(eCallMode_Carrier, Output::Earpiece, false, false));
    EXPECT_EQ(s.log, (std::vector<std::string>{"verb Voice Call"}));
    EXPECT_EQ(s.verb, "HiFi");
    EXPECT_EQ(s.enabled, (std::vector<std::string>{"Speaker", "Mic"}));
}

TEST(UcmRouter, AFailedDeviceIsReportedAndTheRestStillDone)
{
    FakeUcm::State s;
    s.failOn = "enable Earpiece";
    UcmRouter r = router(s);
    EXPECT_FALSE(r.apply(eCallMode_Carrier, Output::Earpiece, false, false));
    EXPECT_EQ(s.verb, "Voice Call");
    EXPECT_EQ(s.enabled, (std::vector<std::string>{"Mic"}));
}

TEST(UcmRouter, WithoutABackendNothingHappens)
{
    UcmRouter r{nullptr};
    EXPECT_FALSE(r.apply(eCallMode_Carrier, Output::Earpiece, false, false));
    EXPECT_TRUE(r.plan(eCallMode_Carrier, Output::Earpiece, false, false).verb.empty());
}

TEST(UcmRouter, ThePlanIsWhatIsApplied)
{
    FakeUcm::State s;
    UcmRouter r = router(s);
    const UcmRoute::Plan p = r.plan(eCallMode_Carrier, Output::Headphones, true, false);
    EXPECT_EQ(p, (UcmRoute::Plan{"Voice Call", {"Headphones", "Headset"}}));
    ASSERT_TRUE(r.apply(eCallMode_Carrier, Output::Headphones, true, false));
    EXPECT_EQ(s.verb, p.verb);
    EXPECT_EQ(s.enabled, p.devices);
}

} // namespace

TEST(UcmRoute, CallVolumeLevelsAreSixDecibelsApart)
{
    EXPECT_DOUBLE_EQ(UcmRoute::callVolumeDb(100), 0.0);
    EXPECT_DOUBLE_EQ(UcmRoute::callVolumeDb(80), -6.0);
    EXPECT_DOUBLE_EQ(UcmRoute::callVolumeDb(20), -24.0);
    // The quietest level is quiet, not silent.
    EXPECT_DOUBLE_EQ(UcmRoute::callVolumeDb(0), -30.0);
    // Out of range is held at the ends, never louder than the profile's level.
    EXPECT_DOUBLE_EQ(UcmRoute::callVolumeDb(150), 0.0);
    EXPECT_DOUBLE_EQ(UcmRoute::callVolumeDb(-5), -30.0);
}

TEST(UcmRouter, ACarrierCallsVolumeGoesOnItsOutputsControl)
{
    FakeUcm::State s;
    UcmRouter r = router(s);
    ASSERT_TRUE(r.apply(eCallMode_Carrier, Output::Speaker, false, false));

    std::string control;
    EXPECT_TRUE(r.applyCallVolume(eCallMode_Carrier, Output::Speaker, 60, control));
    EXPECT_EQ(control, "HP Playback Volume");
    EXPECT_DOUBLE_EQ(s.gains["HP Playback Volume"], -12.0);

    EXPECT_TRUE(r.applyCallVolume(eCallMode_Carrier, Output::Earpiece, 100, control));
    EXPECT_EQ(control, "Speaker Playback Volume");
    EXPECT_DOUBLE_EQ(s.gains["Speaker Playback Volume"], 0.0);
}

TEST(UcmRouter, OnlyACarrierCallsVolumeIsTheCodecs)
{
    FakeUcm::State s;
    UcmRouter r = router(s);
    std::string control = "stale";
    // A VoIP call is heard through PulseAudio, which has its own volume;
    // outside a call the profile's level stays for ringtones and media.
    EXPECT_FALSE(r.applyCallVolume(eCallMode_Voip, Output::Speaker, 20, control));
    EXPECT_FALSE(r.applyCallVolume(eCallMode_None, Output::Speaker, 20, control));
    EXPECT_TRUE(control.empty());
    EXPECT_TRUE(s.gains.empty());
}

TEST(UcmRouter, AnOutputWithoutAVolumeControlIsLeftAlone)
{
    FakeUcm::State s;
    s.volumes.erase("Speaker");
    UcmRouter r = router(s);
    std::string control;
    EXPECT_FALSE(r.applyCallVolume(eCallMode_Carrier, Output::Speaker, 40, control));
    EXPECT_TRUE(control.empty());
    EXPECT_TRUE(s.gains.empty());

    s.failOn = "volume Speaker Playback Volume";
    EXPECT_FALSE(r.applyCallVolume(eCallMode_Carrier, Output::Earpiece, 40, control));
}
