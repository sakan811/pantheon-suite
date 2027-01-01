// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Headless checks of the session, the render, the project file and the MCP server, with plugins made in code (TestPlugin.h).
// Set OLYMPUS_PLUGIN_DIR to a folder with built plugin bundles to add the check against the real ones.

#include "Support.h"
#include "ClipStretchTests.h"
#include "StretchToolTests.h"
#include "PlaylistTests.h"
#include "RippleTests.h"
#include "ClipEffectsTests.h"
#include "SceneTests.h"
#include "SoloTests.h"
#include "InsertPointTests.h"
#include "MutePointTests.h"
#include "WidthTests.h"
#include "SidechainTests.h"
#include "ExportTests.h"
#include "MidiToolTests.h"
#include "CapabilityTests.h"
#include "BatchTests.h"
#include "SnapshotTests.h"
#include "TemplateTests.h"
#include "ResourceTests.h"
#include "JournalTests.h"
#include "LibraryTests.h"
#include "MidiSplitTests.h"
#include "MidiWriteTests.h"
#include "ExportFormatTests.h"
#include "ControllerTests.h"
#include "ControllerEditTests.h"
#include "ImportSessionTests.h"
#include "ImportSessionClipTests.h"
#include "ImportSessionMixTests.h"
#include "ImportSessionLimitTests.h"
#include "ImportSessionTempoTests.h"
#include "LiveLoudnessTests.h"
#include "RetireTests.h"
#include "WetDryTests.h"
#include "CompensationFadeTests.h"
#include "SidechainTimingTests.h"
#include "ProfileTests.h"
#include "TakeControllerTests.h"
#include "ListenTests.h"
#include "ListenMixTests.h"
#include "ListenChainTests.h"
#include "CheckToolTests.h"
#include "ReaperImportTests.h"
#include "EditDataTests.h"
#include "TrackMoveTests.h"
#include "CrudTests.h"
#include "TrackCopyTests.h"
#include "ServerSettingsTests.h"
#include "SoundLibraryTests.h"
#include "SoundDetectTests.h"
#include "ExportRateTests.h"
#include "ControllerKindTests.h"

// The checks of Cases/*.cpp, one file per topic.
void catalogChecks();
void catalogCacheChecks();
void tempoProjectChecks();
void suiteNamesMatchPlugins();
void trackChecks();
void renderChecks();
void realtimeChecks();
void projectChecks();
void chainChecks();
void clipChecks();
void poolChecks();
void markerChecks();
void projectV2Checks();
void legacyChecks();
void missingAudioChecks();
void metronomeChecks();
void headChecks();
void editChecks();
void masterChecks();
void describeChecks();
void mcpChecks();
void mcpTimelineChecks();
void realPlugins();
void splitChecks();
void moveChecks();
void trimChecks();
void mixEditChecks();
void snapChecks();
void undoChecks();
void fixChecks();
void monitorChecks();
void monitorStateChecks();
void bypassFadeChecks();
void recorderChecks();
void finishChecks();
void recordSettingsChecks();
void deviceRateChecks();
void busChecks();
void addClipLockChecks();
void latencyChecks();
void settingsFileChecks();
void mcpUndoChecks();
void takeAndNameChecks();
void clipboardChecks();
void mcpCopyChainChecks();
void copyChainLockChecks();
void processBlockChunkChecks();
void recorderChunkAtomicityChecks();
void mcpSetChainChecks();
void mcpIndexValidationChecks();
void projectValidationChecks();
void catalogSafetyAndScanChecks();
void analyzeChecks();
void mcpAnalyzeAudioChecks();
void delayRingAndRelativePathChecks();
void batch1FixesChecks();
void projectBoundsChecks();
void takeStartAndLimitChecks();
void mcpGuardsChecks();
void batch2FixesChecks();
void midiAndSnapshotChecks();
void automationCurvesChecks();
void offlineScopePrePreparedChecks();
void masterBusFxChainChecks();
void perSlotWetDryChecks();
void structuralUndoChecks();
void trackFreezeChecks();
void busSendSidechainChecks();
void trackInstrumentSlotChecks();
void missingAudioRelinkChecks();
void midiFileChecks();
void trackColourGroupChecks();
void layeredClipChecks();
void automationModeChecks();
void punchChecks();
void monitoringChecks();
void midiInputChecks();
void loopRecordingChecks();
void pumpedCreateChecks();
void tempoMapToolChecks();
void beatLockChecks();
void routeLatencyChecks();
void realtimeAllocationChecks();
void sendLineIdentityChecks();
void transportTableChecks();
void engineStatsChecks();
void engineStatsOwnershipChecks();
void engineFiguresChecks();
void measureEngineChecks();
void mcpEngineStatsChecks();
void engineReportChecks();
void engineResetChecks();
void parallelTrackChecks();
void smallEditChecks();
void sharedFileChecks();
void builtPresets();

void* operator new (std::size_t size)
{
    if (allocationProbe::counting) ++allocationProbe::allocations;
    if (allocationProbe::everyThread.load (std::memory_order_relaxed)) allocationProbe::everyThreadCount.fetch_add (1, std::memory_order_relaxed);
    if (void* p = std::malloc (size > 0 ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[] (std::size_t size)
{
    if (allocationProbe::counting) ++allocationProbe::allocations;
    if (allocationProbe::everyThread.load (std::memory_order_relaxed)) allocationProbe::everyThreadCount.fetch_add (1, std::memory_order_relaxed);
    if (void* p = std::malloc (size > 0 ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }

int main (int argc, char* argv[])
{
    if (argc == 3 && juce::String (argv[1]) == "--hold-settings")
        return holdSettings (juce::File (juce::String::fromUTF8 (argv[2])));
    const juce::String only = argc == 2 ? juce::String::fromUTF8 (argv[1]) : juce::String(); // part of a name: "OlympusTests engine" runs the checks of the engine
    juce::ScopedJuceInitialiser_GUI gui;
    struct Check { const char* name; void (*run)(); };
    static constexpr Check kChecks[] = {
        { "catalogChecks", catalogChecks },
        { "catalogCacheChecks", catalogCacheChecks },
        { "tempoChecks", tempoChecks },
        { "tempoProjectChecks", tempoProjectChecks },
        { "suiteNamesMatchPlugins", suiteNamesMatchPlugins },
        { "trackChecks", trackChecks },
        { "renderChecks", renderChecks },
        { "realtimeChecks", realtimeChecks },
        { "projectChecks", projectChecks },
        { "chainChecks", chainChecks },
        { "clipChecks", clipChecks },
        { "poolChecks", poolChecks },
        { "markerChecks", markerChecks },
        { "projectV2Checks", projectV2Checks },
        { "legacyChecks", legacyChecks },
        { "missingAudioChecks", missingAudioChecks },
        { "metronomeChecks", metronomeChecks },
        { "headChecks", headChecks },
        { "editChecks", editChecks },
        { "masterChecks", masterChecks },
        { "describeChecks", describeChecks },
        { "mcpChecks", mcpChecks },
        { "protocolOutChecks", protocolOutChecks },
        { "mcpTimelineChecks", mcpTimelineChecks },
        { "realPlugins", realPlugins },
        { "splitChecks", splitChecks },
        { "moveChecks", moveChecks },
        { "trimChecks", trimChecks },
        { "mixEditChecks", mixEditChecks },
        { "snapChecks", snapChecks },
        { "undoChecks", undoChecks },
        { "fixChecks", fixChecks },
        { "monitorChecks", monitorChecks },
        { "bypassFadeChecks", bypassFadeChecks },
        { "compensationFadeChecks", compensationFadeChecks },
        { "unfreezeFadeChecks", unfreezeFadeChecks },
        { "monitorStateChecks", monitorStateChecks },
        { "recorderChecks", recorderChecks },
        { "finishChecks", finishChecks },
        { "recordSettingsChecks", recordSettingsChecks },
        { "deviceRateChecks", deviceRateChecks },
        { "busChecks", busChecks },
        { "addClipLockChecks", addClipLockChecks },
        { "latencyChecks", latencyChecks },
        { "settingsFileChecks", settingsFileChecks },
        { "mcpUndoChecks", mcpUndoChecks },
        { "takeAndNameChecks", takeAndNameChecks },
        { "clipboardChecks", clipboardChecks },
        { "mcpCopyChainChecks", mcpCopyChainChecks },
        { "copyChainLockChecks", copyChainLockChecks },
        { "processBlockChunkChecks", processBlockChunkChecks },
        { "recorderChunkAtomicityChecks", recorderChunkAtomicityChecks },
        { "mcpSetChainChecks", mcpSetChainChecks },
        { "mcpIndexValidationChecks", mcpIndexValidationChecks },
        { "projectValidationChecks", projectValidationChecks },
        { "catalogSafetyAndScanChecks", catalogSafetyAndScanChecks },
        { "analyzeChecks", analyzeChecks },
        { "mcpAnalyzeAudioChecks", mcpAnalyzeAudioChecks },
        { "delayRingAndRelativePathChecks", delayRingAndRelativePathChecks },
        { "batch1FixesChecks", batch1FixesChecks },
        { "projectBoundsChecks", projectBoundsChecks },
        { "takeStartAndLimitChecks", takeStartAndLimitChecks },
        { "mcpGuardsChecks", mcpGuardsChecks },
        { "batch2FixesChecks", batch2FixesChecks },
        { "midiAndSnapshotChecks", midiAndSnapshotChecks },
        { "automationCurvesChecks", automationCurvesChecks },
        { "offlineScopePrePreparedChecks", offlineScopePrePreparedChecks },
        { "masterBusFxChainChecks", masterBusFxChainChecks },
        { "perSlotWetDryChecks", perSlotWetDryChecks },
        { "structuralUndoChecks", structuralUndoChecks },
        { "trackFreezeChecks", trackFreezeChecks },
        { "busSendSidechainChecks", busSendSidechainChecks },
        { "trackInstrumentSlotChecks", trackInstrumentSlotChecks },
        { "missingAudioRelinkChecks", missingAudioRelinkChecks },
        { "midiFileChecks", midiFileChecks },
        { "trackColourGroupChecks", trackColourGroupChecks },
        { "layeredClipChecks", layeredClipChecks },
        { "automationModeChecks", automationModeChecks },
        { "punchChecks", punchChecks },
        { "monitoringChecks", monitoringChecks },
        { "midiInputChecks", midiInputChecks },
        { "loopRecordingChecks", loopRecordingChecks },
        { "pumpedCreateChecks", pumpedCreateChecks },
        { "tempoMapToolChecks", tempoMapToolChecks },
        { "beatLockChecks", beatLockChecks },
        { "routeLatencyChecks", routeLatencyChecks },
        { "realtimeAllocationChecks", realtimeAllocationChecks },
        { "sendLineIdentityChecks", sendLineIdentityChecks },
        { "transportTableChecks", transportTableChecks },
        { "engineStatsChecks", engineStatsChecks },
        { "engineStatsOwnershipChecks", engineStatsOwnershipChecks },
        { "engineFiguresChecks", engineFiguresChecks },
        { "measureEngineChecks", measureEngineChecks },
        { "mcpEngineStatsChecks", mcpEngineStatsChecks },
        { "engineReportChecks", engineReportChecks },
        { "engineResetChecks", engineResetChecks },
        { "parallelTrackChecks", parallelTrackChecks },
        { "stretchChecks", stretchChecks },
        { "clipStretchChecks", clipStretchChecks },
        { "stretchToolChecks", stretchToolChecks },
        { "playlistChecks", playlistChecks },
        { "rippleChecks", rippleChecks },
        { "clipEffectsChecks", clipEffectsChecks },
        { "sceneChecks", sceneChecks },
        { "soloChecks", soloChecks },
        { "insertPointChecks", insertPointChecks },
        { "mutePointChecks", mutePointChecks },
        { "widthChecks", widthChecks },
        { "sidechainChecks", sidechainChecks },
        { "exportChecks", exportChecks },
        { "midiToolChecks", midiToolChecks },
        { "capabilityChecks", capabilityChecks },
        { "batchChecks", batchChecks },
        { "snapshotChecks", snapshotChecks },
        { "templateChecks", templateChecks },
        { "resourceChecks", resourceChecks },
        { "journalChecks", journalChecks },
        { "libraryChecks", libraryChecks },
        { "midiWriteChecks", midiWriteChecks },
        { "exportFormatChecks", exportFormatChecks },
        { "controllerChecks", controllerChecks },
        { "importSessionChecks", importSessionChecks },
        { "importSessionClipChecks", importSessionClipChecks },
        { "importSessionMixChecks", importSessionMixChecks },
        { "importSessionTempoChecks", importSessionTempoChecks },
        { "importSessionLimitChecks", importSessionLimitChecks },
        { "takeControllerChecks", takeControllerChecks },
        { "controllerEditChecks", controllerEditChecks },
        { "reaperImportChecks", reaperImportChecks },
        { "liveLoudnessChecks", liveLoudnessChecks },
        { "profileChecks", profileChecks },
        { "editDataChecks", editDataChecks },
        { "smallEditChecks", smallEditChecks },
        { "sharedFileChecks", sharedFileChecks },
        { "trackMoveChecks", trackMoveChecks },
        { "crudChecks", crudChecks },
        { "listenChecks", listenChecks },
        { "listenMixChecks", listenMixChecks },
        { "listenChainChecks", listenChainChecks },
        { "checkToolChecks", checkToolChecks },
        { "midiSplitChecks", midiSplitChecks },
        { "trackCopyChecks", trackCopyChecks },
        { "serverSettingsChecks", serverSettingsChecks },
        { "soundLibraryChecks", soundLibraryChecks },
        { "soundDetectChecks", soundDetectChecks },
        { "exportRateChecks", exportRateChecks },
        { "controllerKindChecks", controllerKindChecks },
        { "sidechainTimingChecks", sidechainTimingChecks },
        { "retireChecks", retireChecks },
        { "wetDryChecks", wetDryChecks },
        { "builtPresets", builtPresets },
    };
    int ran = 0;
    for (const auto& c : kChecks)
        if (only.isEmpty() || juce::String (c.name).containsIgnoreCase (only))
        {
            c.run();
            ++ran;
        }
    test::check (ran > 0, "a check was run");
    tempFolder().deleteRecursively();
    return test::finish ("OlympusTests");
}
