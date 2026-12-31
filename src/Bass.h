#pragma once
// Sound page: louder footsteps and headshots, or a bass boost, for everything the PC plays. Nothing is injected into a game. Two ways, whichever
// works on the output Windows plays on:
//  - Windows' own effects (Windows 11): the settings behind "Enhancements" in the sound settings. Nothing to install.
//  - Equalizer APO (equalizerapo.com), if the user installed it for that output. It replaces Windows' effects there, and
//    we write its settings file, which it reloads by itself.
#include <string>
#include <vector>

// Never steps and bass together: a bass boost lowers everything above it by up to 20 dB, which is where steps and headshots are.
enum SoundMode { SOUND_OFF = 0, SOUND_STEPS = 1, SOUND_BASS = 2 };
struct SoundSettings {
    int mode = SOUND_OFF;
    int gain = 12;                    // bass: dB
    int hz = 80;                      // bass: boosts what is below this, 50..300
    int cut = 200;                    // steps: removes rumble below this, 50..300
    bool protect = false;             // Equalizer APO only: enough headroom that nothing distorts (Windows always does this)
    bool operator==(const SoundSettings&) const = default;
};

enum class SoundPath { NoOutput, Windows, Apo, EffectsOff, NotSupported };
struct SoundOutput {
    SoundPath path = SoundPath::NoOutput;
    std::wstring name, id;            // the output Windows plays on
    SoundSettings now;                // what it is set to
    bool apoInstalled = false;
    int MaxGain() const { return path == SoundPath::Apo ? 24 : 21; }
    int Step() const { return path == SoundPath::Apo ? 1 : 3; }      // Windows only knows steps of 3 dB
    bool Ready() const { return path == SoundPath::Windows || path == SoundPath::Apo; }
};
SoundOutput ReadSound();
enum { BASS_OK = 0, BASS_NO_APO = 3, BASS_FAILED = 4, BASS_DENIED = 5 };
int ApplySound(const SoundOutput& to, const SoundSettings& s);

struct BassFilter { bool shelf; double fc, gain, q; };           // low shelf (fc: its middle) or peak
std::vector<BassFilter> BassFilters(const SoundSettings& s);     // what Equalizer APO is told
double BassPreamp(const SoundSettings& s);                       // dB, 0 or less
double SoundLevel(SoundPath path, const SoundSettings& s, double hz);   // dB up or down at one pitch, for the graph
struct StepsEffect { double steps, afterShots, headshots, gunfire, rumble; };
StepsEffect StepsLevels(SoundPath path, const SoundSettings& s);        // dB, what the steps mode does to each kind of sound

std::wstring BassConfigDir();                                    // empty: Equalizer APO isn't installed
void UpdateOldBass();                                            // turns settings from older versions into today's

// Equalizer APO's part in an elevated copy of this exe ("--bass <args>"), for PCs where its folder is locked.
std::wstring BassArgs(const SoundSettings& s);
int BassApplyArgs(const std::wstring& args);