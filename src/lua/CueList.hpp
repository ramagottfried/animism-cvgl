#pragma once

#include <string>
#include <vector>

// A snapshot of the cues a show can enter, for the inspector and the console's `l`.
struct CueList
{
  std::vector<std::string> order;  // the cue order's names as last read; index 0 = cue 1
  std::vector<std::string> shared; // lua-lib/cues cues, canonical names, sorted
  int number = 0;                  // the current cue's number; 0: not in the order, or none
  std::string name;                // the current cue's canonical name; "": none
};

// A row clicked in the GUI: `number` for an order row, else 0 and `name`.
struct CuePick
{
  int number = 0;
  std::string name;
};
