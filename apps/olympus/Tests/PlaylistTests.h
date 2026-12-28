// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Check.h"

#include <cstdio>

// [96] Playlists (P4 slice 1): a track keeps several named alternatives of its clips and one of them plays. New (copy or empty), switch,
// rename and delete, each with its refusals, one undo step and redo; a switch away and back renders the same bytes; a copy edited does not
// change the original; the project round trip (version 7, and a project without playlists keeps its version); the structural undo; the
// rate and the tempo with a beat-locked clip on a playlist that does not play; a missing file there; the take groups; the MCP tools.
namespace playlisttest
{
inline juce::String namesOf (const olympus::Session& s, int track)
{
    return s.tracks[(size_t) track]->playlistNames().joinIntoString (",");
}

inline juce::MemoryBlock bytesOf (const juce::File& file)
{
    juce::MemoryBlock b;
    file.loadFileAsData (b);
    return b;
}

// Renders the session's mix into a folder of its own (`name`) and returns the mix.wav it wrote.
inline juce::File renderMixTo (olympus::Session& s, const juce::String& name)
{
    olympus::RenderOptions o;
    o.folder = tempFolder().getChildFile ("playlists").getChildFile (name);
    o.folder.createDirectory();
    o.writeStems = false;
    olympus::RenderResult rr;
    juce::String err;
    s.renderStems (o, rr, err);
    return juce::File (rr.mixFile);
}

// The state an undo step must bring back: the names, the active index and the clips of the playing playlist.
inline juce::String stateOf (const olympus::Session& s, int track)
{
    return namesOf (s, track) + " active=" + juce::String (s.tracks[(size_t) track]->activePlaylist)
           + " clips=" + juce::String (s.tracks[(size_t) track]->clips.size());
}
} // namespace playlisttest

inline void playlistChecks()
{
    using namespace playlisttest;
    std::printf ("[96] Playlists: new (copy and empty), switch, rename and delete, with each refusal changing nothing; one undo and redo per operation; a switch away and back renders the same mix.wav; a copy edited leaves the original; save and load keep the playlists (version 7, a project without them stays version 4); a damaged playlist set loads with no clip lost; structural undo keeps the playlists; a rate change and a tempo change move a beat-locked clip on a playlist that does not play; a missing file there is kept and relinked; the take groups count it; the MCP tools\n");
    tempFolder().getChildFile ("playlists").createDirectory();
    juce::String err;
    const auto y = makeWav ("playlists/y.wav", 48000.0, 2, 48000, 0.5f, 440.0);
    const auto x = makeWav ("playlists/x.wav", 48000.0, 2, 48000, 0.25f, 300.0);

    // 1. new: a copy of the playing clips or an empty one; it plays; the name is the next free one when none is given
    {
        Session s;
        s.addTrack (y, "A", err);
        Editor ed (s);
        test::check (ed.newPlaylist (0, "", true, err) && namesOf (s, 0) == "Playlist 1,Playlist 2" && s.tracks[0]->activePlaylist == 1
                         && s.tracks[0]->clips.size() == 1 && s.tracks[0]->playlists[0].name == "Playlist 1" && s.tracks[0]->playlists[0].clips.size() == 1
                         && s.tracks[0]->playlists[1].clips.empty(),
                     "a new playlist with a copy is 'Playlist 2' (the next free name), it plays, and holds the copy of the clips");
        test::check (ed.newPlaylist (0, "Empty", false, err) && namesOf (s, 0) == "Playlist 1,Playlist 2,Empty" && s.tracks[0]->clips.empty()
                         && s.tracks[0]->playlists[1].clips.size() == 1,
                     "a new empty playlist plays with no clips, and the previous one keeps its clip");
    }

    // 2. the refusals of new: a duplicate name, a bad track, a bus, a frozen track; nothing changes
    {
        Session s;
        s.addTrack (y, "A", err);
        Editor ed (s);
        const auto before = stateOf (s, 0);
        const auto label = ed.undoLabel();
        test::check (! ed.newPlaylist (0, "playlist 1", true, err) && err.contains ("already") && stateOf (s, 0) == before && ed.undoLabel() == label,
                     "a new playlist named as the implicit one ('playlist 1', any case) is refused with the reason, and changes nothing");
        test::check (! ed.newPlaylist (7, "B", true, err) && err.contains ("No track") && stateOf (s, 0) == before,
                     "a track that is not there is refused");
        const int bus = ed.addBusTrack ("Bus", err);
        test::check (bus >= 0 && ! ed.newPlaylist (bus, "B", true, err) && err.contains ("bus"), "a bus track is refused: it has no clips");
        test::check (ed.freezeTrack (0, tempFolder().getChildFile ("playlists/frozen.wav"), err) && ! ed.newPlaylist (0, "B", true, err) && err.contains ("frozen"),
                     "a frozen track is refused for a new playlist");
        test::check (ed.unfreezeTrack (0, err) && ed.newPlaylist (0, "B", true, err), "the same track takes one again once it is unfrozen");
    }

    // 3. switch: the clips move with the playlist; an unknown name is refused; the playing name changes nothing (no undo step)
    {
        Session s;
        s.addTrack (y, "A", err);
        Editor ed (s);
        ed.newPlaylist (0, "Empty", false, err);
        const auto label = ed.undoLabel();
        test::check (ed.switchPlaylist (0, "Playlist 1", err) && s.tracks[0]->clips.size() == 1 && s.tracks[0]->playlists[1].clips.empty()
                         && s.tracks[0]->activePlaylist == 0,
                     "a switch plays the other playlist and keeps the clips of the one that stops in it");
        test::check (! ed.switchPlaylist (0, "Nope", err) && err.contains ("no playlist called") && s.tracks[0]->activePlaylist == 0,
                     "an unknown name is refused with the playlists it has");
        const auto before = ed.undoLabel();
        test::check (ed.switchPlaylist (0, "playlist 1", err) && ed.undoLabel() == before && ed.undoLabel() != label,
                     "switching to the playlist that plays changes nothing and adds no undo step");
    }

    // 4. rename: the playing one too; a duplicate (any case), a blank and an unknown name are refused
    {
        Session s;
        s.addTrack (y, "A", err);
        Editor ed (s);
        ed.newPlaylist (0, "Empty", false, err);
        test::check (ed.renamePlaylist (0, "Empty", "Silence", err) && namesOf (s, 0) == "Playlist 1,Silence", "a playlist is renamed, the one that plays too");
        test::check (ed.renamePlaylist (0, "Silence", "playlist 1", err) == false && err.contains ("already") && namesOf (s, 0) == "Playlist 1,Silence",
                     "a rename to a name another playlist has (any case) is refused");
        test::check (ed.renamePlaylist (0, "Silence", "   ", err) == false && err.contains ("empty") && namesOf (s, 0) == "Playlist 1,Silence",
                     "a blank name is refused");
        test::check (ed.renamePlaylist (0, "Gone", "X", err) == false && err.contains ("no playlist called"), "an unknown playlist is refused");
    }

    // 5. delete: the playing one is refused; a non-playing one goes, and the playing index follows
    {
        Session s;
        s.addTrack (y, "A", err);
        Editor ed (s);
        ed.newPlaylist (0, "B", true, err);
        ed.newPlaylist (0, "C", false, err);   // Playlist 1, B, C (C plays)
        test::check (! ed.deletePlaylist (0, "C", err) && err.contains ("plays") && namesOf (s, 0) == "Playlist 1,B,C",
                     "the playing playlist cannot be deleted: the reason says to switch first");
        test::check (ed.deletePlaylist (0, "Playlist 1", err) && namesOf (s, 0) == "B,C" && s.tracks[0]->activePlaylist == 1,
                     "a playlist before the playing one is deleted and the playing index follows it");
        test::check (! ed.deletePlaylist (0, "Nope", err) && namesOf (s, 0) == "B,C", "an unknown playlist is refused");
    }

    // 6. one undo and one redo per operation, each bringing back the state it had
    {
        Session s;
        s.addTrack (y, "A", err);
        Editor ed (s);
        const auto start = stateOf (s, 0);
        ed.newPlaylist (0, "Empty", false, err);
        const auto afterNew = stateOf (s, 0);
        test::check (ed.undo() && stateOf (s, 0) == start && ed.redo() && stateOf (s, 0) == afterNew, "a new playlist: one undo gives the old state, redo the new");
        ed.switchPlaylist (0, "Playlist 1", err);
        const auto afterSwitch = stateOf (s, 0);
        test::check (ed.undo() && stateOf (s, 0) == afterNew && ed.redo() && stateOf (s, 0) == afterSwitch, "a switch: one undo and one redo");
        ed.renamePlaylist (0, "Empty", "Quiet", err);
        const auto afterRename = stateOf (s, 0);
        test::check (ed.undo() && stateOf (s, 0) == afterSwitch && ed.redo() && stateOf (s, 0) == afterRename, "a rename: one undo and one redo");
        ed.deletePlaylist (0, "Quiet", err);   // not playing: Playlist 1 plays
        const auto afterDelete = stateOf (s, 0);
        test::check (ed.undo() && stateOf (s, 0) == afterRename && ed.redo() && stateOf (s, 0) == afterDelete, "a delete: one undo gets the playlist back with its place, redo removes it");
    }

    // 7. switching away and back renders the same mix.wav, byte for byte
    {
        Session s;
        s.addTrack (y, "A", err);
        Editor ed (s);
        const auto first = bytesOf (renderMixTo (s, "mix-first"));
        ed.newPlaylist (0, "Other", false, err);
        s.addClip (0, x, 0, err);
        const auto other = bytesOf (renderMixTo (s, "mix-other"));
        ed.switchPlaylist (0, "Playlist 1", err);
        const auto back = bytesOf (renderMixTo (s, "mix-back"));
        ed.switchPlaylist (0, "Other", err);
        const auto again = bytesOf (renderMixTo (s, "mix-again"));
        test::check (first.getSize() > 0 && first == back, "the playlist that plays again renders the same mix.wav bytes");
        test::check (other.getSize() > 0 && other != first && other == again, "the other playlist renders its own mix, the same bytes each time it plays");
    }

    // 8. a clip edited on a copy leaves the original alone
    {
        Session s;
        s.addTrack (y, "A", err);
        Editor ed (s);
        ed.newPlaylist (0, "Copy", true, err);
        test::check (ed.setClipGain (0, 0, -6.0f, err) && s.tracks[0]->clips[0].gainDb == -6.0f, "the copy's clip takes the gain");
        ed.switchPlaylist (0, "Playlist 1", err);
        test::check (s.tracks[0]->clips[0].gainDb == 0.0f, "the original playlist's clip keeps its gain");
    }

    // 9. save and load: the playlists come back (version 7); a project without any keeps version 4; a damaged set loads with nothing lost
    {
        Session s;
        s.addTrack (y, "A", err);
        Editor ed (s);
        ed.newPlaylist (0, "Second", false, err);
        s.addClip (0, x, 0, err);
        ed.switchPlaylist (0, "Playlist 1", err);
        const auto file = tempFolder().getChildFile ("playlists/roundtrip.olympus");
        test::check (s.save (file, err), "a project with playlists saves: " + err);
        const auto xml = s.toXml (file);
        test::check (xml != nullptr && xml->getIntAttribute ("version") == 7 && xml->toString().contains ("<Playlist"), "a project with playlists is written as version 7");
        Session t;
        test::check (t.load (file, err) && namesOf (t, 0) == "Playlist 1,Second" && t.tracks[0]->activePlaylist == 0
                         && t.tracks[0]->playlists[1].clips.size() == 1 && t.tracks[0]->clips.size() == 1,
                     "the loaded track has its playlists, the one that played is playing, and the other keeps its clip");
        test::check (sameSamples (mixOf (s, 0, 0, 48000), mixOf (t, 0, 0, 48000), 0, 48000), "the loaded render is the saved one");

        Session u;
        u.addTrack (y, "B", err);
        const auto plain = u.toXml (tempFolder().getChildFile ("playlists/plain.olympus"));
        test::check (plain != nullptr && plain->getIntAttribute ("version") == 4 && ! plain->toString().contains ("<Playlist"),
                     "a project without playlists keeps version 4 and writes no Playlist");

        const auto damaged = tempFolder().getChildFile ("playlists/damaged.olympus");
        damaged.replaceWithText ("<OlympusProject version=\"7\" sampleRate=\"48000\"><Track name=\"A\">"
                                 "<Clip name=\"y\" file=\"" + y.getFullPathName() + "\" path=\"" + y.getFullPathName()
                                 + "\" start=\"0\" offset=\"0\" length=\"48000\"/>"
                                 "<Playlist name=\"\" active=\"true\"/>"
                                 "<Playlist name=\"X\" active=\"true\"><Clip name=\"x\" file=\"" + x.getFullPathName() + "\" path=\"" + x.getFullPathName()
                                 + "\" start=\"0\" offset=\"0\" length=\"48000\"/></Playlist>"
                                 "<Playlist name=\"x\" active=\"false\"/></Track></OlympusProject>");
        Session d;
        test::check (d.load (damaged, err) && d.tracks[0]->clips.size() == 1 && d.tracks[0]->playlists.size() == 3 && d.tracks[0]->activePlaylist == 0
                         && d.tracks[0]->playlists[1].clips.size() == 1 && ! d.warnings.isEmpty(),
                     "a playlist set with a blank name, two active ones and a repeated name loads, keeps its clips, and says so");
        test::check (namesOf (d, 0) == "Playlist 1,X,x 2", "the blank name is named, the repeat gets a number: " + namesOf (d, 0));
    }

    // 10. structural undo (remove the track, undo) gives the playlists back
    {
        Session s;
        s.addTrack (y, "A", err);
        s.addTrack (x, "B", err);
        Editor ed (s);
        ed.newPlaylist (0, "Second", false, err);
        ed.switchPlaylist (0, "Playlist 1", err);
        test::check (ed.removeTrack (1, err) && ed.undo() && s.tracks.size() == 2 && namesOf (s, 0) == "Playlist 1,Second" && s.tracks[0]->activePlaylist == 0,
                     "removing a track and undoing it keeps the playlists and the playing one");
    }

    // 11. a rate change and a tempo change move a beat-locked clip on a playlist that does not play
    {
        Session s;
        s.addTrack (y, "A", err);
        Editor ed (s);
        ed.newPlaylist (0, "B", true, err);
        ed.moveClip (0, 0, 24000, err);
        ed.setClipLock (0, 0, true, err);   // beat 1 at 120 bpm
        ed.switchPlaylist (0, "Playlist 1", err);
        test::check (s.tracks[0]->playlists[1].clips[0].start == 24000 && s.tracks[0]->playlists[1].clips[0].beatLocked,
                     "the beat-locked clip sits on the playlist that does not play, at 24000 samples");
        test::check (s.adoptRate (96000.0, err) && s.tracks[0]->playlists[1].clips[0].start == 48000 && s.tracks[0]->playlists[1].clips[0].length == 96000
                         && s.tracks[0]->playlists[1].clips[0].audio->getNumSamples() == 96000,
                     "a rate change to 96 kHz moves the clip to 48000 and resamples it, and its length too");
        test::check (ed.setTempo (0.0, 60.0, err) && s.tracks[0]->playlists[1].clips[0].start == 96000,
                     "a tempo change to 60 bpm moves the beat-locked clip to its beat (96000 samples at 96 kHz)");
        test::check (ed.undo() && s.tracks[0]->playlists[1].clips[0].start == 48000, "one undo puts the clip back at its beat");
    }

    // 12. a missing file on a playlist that does not play is kept, and relinked by its old path
    {
        Session s;
        s.addTrack (y, "A", err);
        const auto z = makeWav ("playlists/z.wav", 48000.0, 2, 48000, 0.25f, 300.0);
        Editor ed (s);
        ed.newPlaylist (0, "Missing", false, err);
        s.addClip (0, z, 0, err);
        ed.switchPlaylist (0, "Playlist 1", err);
        const auto file = tempFolder().getChildFile ("playlists/missing.olympus");
        s.save (file, err);
        z.deleteFile();
        Session t;
        test::check (t.load (file, err) && t.tracks[0]->playlists[1].clips.size() == 1 && t.tracks[0]->playlists[1].clips[0].audio == nullptr
                         && t.hasMissingAudio(), "a missing file on the playlist that does not play is kept and reported");
        const auto found = makeWav ("playlists/x-found.wav", 48000.0, 2, 48000, 0.25f, 300.0);
        int relinked = 0;
        Editor et (t);
        test::check (et.relinkMissingAudio (z, found, relinked, err) && relinked == 1 && t.tracks[0]->playlists[1].clips[0].audio != nullptr,
                     "the missing clip on the other playlist is relinked by its old path");
    }

    // 13. the next take group counts the takes on a playlist that does not play
    {
        Session s;
        s.addTrack (y, "A", err);
        Editor ed (s);
        ed.newPlaylist (0, "Takes", false, err);
        s.addClip (0, x, 0, err);
        ed.switchPlaylist (0, "Playlist 1", err);
        s.tracks[0]->playlists[1].clips[0].takeGroup = 5;
        test::check (ed.newTakeGroup() == 6, "a take group on a playlist that does not play is counted: the next is 6");
    }

    // 14. the MCP tools: list, new, switch, rename, delete, the refusals as isError, and the number of tools
    {
        Session s;
        s.addTrack (y, "A", err);
        McpServer server (s);
        const auto list = toolJson (toolCall (server, "list_playlists", "{\"track\":0}"));
        test::check (list["playlists"].getArray() != nullptr && list["playlists"].getArray()->size() == 1 && (bool) list["playlists"][0]["playing"],
                     "list_playlists reports the implicit playlist as playing");
        const auto made = toolCall (server, "new_playlist", "{\"track\":0,\"name\":\"Mcp\",\"from\":\"empty\"}");
        test::check (! (bool) made["isError"] && namesOf (s, 0) == "Playlist 1,Mcp", "new_playlist makes an empty playlist and it plays");
        const auto bad = toolCall (server, "new_playlist", "{\"track\":0,\"from\":\"half\"}");
        test::check ((bool) bad["isError"] && toolText (bad).contains ("'from'"), "new_playlist refuses a 'from' that is neither current nor empty, with the reason");
        test::check ((bool) toolCall (server, "delete_playlist", "{\"track\":0,\"name\":\"Mcp\"}")["isError"], "delete_playlist refuses the one that plays");
        test::check (! (bool) toolCall (server, "switch_playlist", "{\"track\":0,\"name\":\"Playlist 1\"}")["isError"]
                         && ! (bool) toolCall (server, "rename_playlist", "{\"track\":0,\"name\":\"Playlist 1\",\"new_name\":\"Main\"}")["isError"]
                         && namesOf (s, 0) == "Main,Mcp", "switch_playlist and rename_playlist work");
        test::check (! (bool) toolCall (server, "delete_playlist", "{\"track\":0,\"name\":\"Mcp\"}")["isError"] && namesOf (s, 0) == "Main",
                     "delete_playlist removes a playlist that does not play");
        juce::var req;
        juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":77,\"method\":\"tools/list\"}", req);
        const auto tools = server.handle (req)["result"]["tools"];
        test::check (tools.getArray() != nullptr && tools.getArray()->size() == test::kToolCount, "the server lists all its tools");
    }
}
