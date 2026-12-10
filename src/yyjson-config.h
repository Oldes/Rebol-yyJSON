//
// Project: Rebol/yyJSON extension
// SPDX-License-Identifier: MIT
// ===========================================================================
// yyjson's configuration, included before yyjson.h by every source using it,
// so the library and the commands see the same declarations.
//

#ifndef YYJSON_CONFIG_H
#define YYJSON_CONFIG_H

// TO-JSON writes Rebol strings itself, but the writer stays compiled for
// yyjson_write_number, which formats numbers several times faster than
// snprintf or Rebol's own forming. JSON pointer/patch, the incremental
// reader and the non-standard extensions (comments, NaN, trailing
// commas...) are not needed.
#define YYJSON_DISABLE_UTILS         1
#define YYJSON_DISABLE_INCR_READER   1
#define YYJSON_DISABLE_NON_STANDARD  1

// yyjson marks its API visibility("default"), which would export all of it
// from this library despite -fvisibility=hidden. Nothing outside needs it.
#define yyjson_api

#endif
