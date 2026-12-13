#if !defined(__APPLE__)
// Non-macOS stub: clipboard file-path paste is a macOS convenience only.
// On Windows/Linux the sampler loads samples via its context menu instead.
#include "ClipboardPath.hpp"

std::string getClipboardFilePath() {
	return std::string();
}
#endif
