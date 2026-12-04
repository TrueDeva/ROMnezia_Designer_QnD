#pragma once

#include <juce_core/juce_core.h>
#include <string_view>

namespace qnd::presets {
inline constexpr int playingNoteLimit = 360;

inline juce::String normalizePlayingNote(const juce::String& note)
{
    return note.replaceCharacters("\r\n\t", "   ").trim().substring(0, playingNoteLimit).trimEnd();
}

inline juce::String builtInPlayingNote(const juce::String& id)
{
    struct Note {
        std::string_view filename;
        const char* text;
    };
    static constexpr Note notes[] {
        {"amber-keys.qndprogram",
         "Play soft electric-piano chords and leave room for the warm pad underneath."},
        {"blue-observatory.qndprogram",
         "Hold a slow chord and let the quiet octave-up pizzicato mark the attack."},
        {"brickwork-bass.qndprogram",
         "Play short, syncopated bass notes to bring out the slap over the fingered layer."},
        {"glass-and-paper.qndprogram",
         "Space out your chord changes so the Fantasia layer and quiet strings can ring."},
        {"legacy-android-farm.qndprogram",
         "Play short notes from C3 to C4, then hold C3 and G3 together. The piano sounds two octaves below the keys."},
        {"legacy-digital-muezzin.qndprogram",
         "Play a single-note line from A3 to F4. Hold the highest note, then leave a beat for the delay to answer."},
        {"legacy-distressed-kittens.qndprogram",
         "Tap short notes around C3 and C4 with gaps, then hold C3 and G3 to hear the pitched-down Water Bells overlap."},
        {"legacy-save-the-pianino.qndprogram",
         "Roll a chord from G2 up to E4, answer it with a melody up to B4, and let the last chord ring."},
        {"legacy-space-voices.qndprogram",
         "Roll a wide chord from F2 to G4 and hold it for two seconds so all three voice layers have time to bloom."},
        {"legacy-space-voices-and-bass.qndprogram",
         "Put a single bass note around F2 under a held chord from C4 to G4. Give the low layers room to speak."},
        {"legacy-sweep-ensemble.qndprogram",
         "Hold a wide chord from F2 to G4 for at least two seconds. Listen for the six layers spreading into different octaves."},
        {"legacy-synth-bass-click.qndprogram",
         "Repeat short C2s, then jump up to C3. Leave a gap after each note so the bass attack stays distinct."},
        {"legacy-the-mohawk.qndprogram",
         "Roll a fanfare up from B2 to C5 and hold the last chord. The orchestral horn layer sounds two octaves lower."},
        {"nightline-bass.qndprogram",
         "Try a low acoustic bass line with a little space between notes."},
        {"pocket-nylon.qndprogram",
         "Pick through an open chord and leave a little space between the nylon strings."},
        {"quiet-choir.qndprogram",
         "Hold simple chords and let the choir settle into the warm pad."},
        {"rain-assembly.qndprogram",
         "Hold widely spaced notes and let the rain texture fill the gaps."},
        {"ribbon-piano.qndprogram",
         "Play a sparse piano melody over sustained notes to let the quiet strings come through."},
        {"signal-toms.qndprogram",
         "Play a pitched tom fill and leave space for the last hit to ring."},
        {"silk-pizzicato.qndprogram",
         "Try a light offbeat pattern to hear the two plucked-string layers together."},
        {"slate-grand.qndprogram",
         "Start with a simple piano part and use the sustain pedal to carry chord changes."},
        {"steam-reed.qndprogram",
         "Give the oboe a single-note melody with a breath between phrases."},
        {"studio-floor.qndprogram",
         "Start with a kick and snare pattern, then try the other sounds on the drum keys."},
        {"tin-roof-break.qndprogram",
         "Build a breakbeat on the Standard kit and alternate strong and soft hits."},
        {"twill-strings.qndprogram",
         "Hold a chord and move one note at a time through the two string layers."},
        {"roadside-bureau-01.qndprogram",
         "Start with an acoustic bass groove, then unmute piano, guitar, or vibraphone to layer it."},
        {"roadside-bureau-02.qndprogram",
         "Play an alto sax phrase, then unmute clarinet or trumpet to try it in unison."},
        {"roadside-bureau-03.qndprogram",
         "Hold a string chord, then unmute harp or banjo to add a plucked attack."},
        {"roadside-bureau-04.qndprogram",
         "Try a harpsichord arpeggio, then unmute celesta or marimba for a different attack."},
        {"roadside-bureau-05.qndprogram",
         "Play clipped jazz guitar chords, then unmute an overdriven guitar or a bass to thicken them."},
        {"roadside-bureau-06.qndprogram",
         "Hold an organ chord, then unmute Choir Aahs or Warm Pad to fill out the sustain."},
        {"roadside-bureau-07.qndprogram",
         "Start with a Bottle Blow melody and unmute Shakuhachi or Tenor Sax to double it."},
        {"roadside-bureau-08.qndprogram",
         "Give Echo Drops a slow figure, then unmute Crystal or Bowed Glass for another texture."},
        {"roadside-bureau-09.qndprogram",
         "Hold a Star Theme chord, then unmute taiko or glockenspiel to accent the attack."},
        {"roadside-bureau-10.qndprogram",
         "Make a beat on the Standard kit, then unmute Distortion Guitar or Ocarina for a different texture."},
    };
    const std::string_view filename(id.toRawUTF8());
    for (const auto& note : notes)
        if (filename == note.filename) return juce::String::fromUTF8(note.text);
    return {};
}
} // namespace qnd::presets
