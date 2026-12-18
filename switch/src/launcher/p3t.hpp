#pragma once

#include <string>

namespace xmb {

// PS3 theme files (.p3t). import_p3t() unpacks one into an ordinary theme
// folder (theme.hpp): background, icons, sounds and colours. Returns "" or
// what went wrong. Nothing in the file is executed.
std::string import_p3t(const std::string& file, const std::string& folder);

// .p3t files in the themes folder that have not been unpacked yet.
bool new_p3t_files();
struct P3tImport {
  int added = 0;
  std::string problem;  // last file that failed: "name: reason"
};
P3tImport import_new_p3t();

}  // namespace xmb
