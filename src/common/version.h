#pragma once

#define PHOSPHOR_VERSION_MAJOR 0
#define PHOSPHOR_VERSION_MINOR 30
#define PHOSPHOR_VERSION_PATCH 0
#define PHOSPHOR_VERSION_STRING "0.30.0"
#define PHOSPHOR_VERSION_WSTRING L"0.30.0"

// The GitHub repository the About tab checks for updates (its builds branch).
#define PHOSPHOR_REPO L"EeK9X/Phosphor"

// Update channels (app rules, "Update channels"): the Experimental build is the same source built with
// -DPHOSPHOR_EXPERIMENTAL. It adds the features listed in EXPERIMENTAL.md and says "Experimental" after the version.
#ifdef PHOSPHOR_EXPERIMENTAL
#define PHOSPHOR_EDITION_WSTRING L" Experimental"
#else
#define PHOSPHOR_EDITION_WSTRING L""
#endif
#define PHOSPHOR_FULL_VERSION_WSTRING PHOSPHOR_VERSION_WSTRING PHOSPHOR_EDITION_WSTRING
#ifndef RC_INVOKED
#ifdef PHOSPHOR_EXPERIMENTAL
constexpr bool kExperimentalBuild = true;
#else
constexpr bool kExperimentalBuild = false;
#endif
#endif
