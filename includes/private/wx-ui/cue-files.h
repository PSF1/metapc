/* MetaPC - the track files a CUE sheet names, so that a CD image goes into a machine file whole. */
#ifndef _CUE_FILES_H_
#define _CUE_FILES_H_

#include <string>
#include <vector>

/* The names after the FILE commands of a CUE sheet, as they are written there, each one once. */
std::vector<std::string> cue_sheet_files(const std::string &cue);

#endif /* _CUE_FILES_H_ */
