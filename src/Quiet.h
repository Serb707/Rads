#pragma once
// Turns music, videos and other programs down while a game is in front, so they don't cover its footsteps. Voice chats stay as they
// are. These are the sliders of Windows' own volume mixer; nothing happens inside the other programs.
#include <string>

void SetQuietDir(const std::wstring& dir);       // call first: the volumes from before are kept there until they are put back
void QuietOthers(unsigned long gamePid);         // call it again now and then: programs that start later are turned down too
// Puts every volume back, unless somebody moved it meanwhile. Cheap if there is nothing to do. last: the app closes, so don't wait for later.
void LoudAgain(bool last = false);
