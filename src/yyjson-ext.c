//
// Project: Rebol/yyJSON extension
// SPDX-License-Identifier: MIT
// ===========================================================================
// Entry points of the JSON codec extension.
//
//   REB_EXT defined ... standalone yyjson-x64.rebx
//   REB_EXT absent .... compiled into the host
//
// (Not named yyjson.c: that is the library's own source, and both would
// compile into a yyjson.o.)
//
// The entry points themselves (RX_Init, RX_Quit, RX_Abi, RX_Call of the
// library build, OS_Init_Ext_Yyjson of the embedded one) are generated into
// gen-yyjson.c. yyjson is compiled into this library, so it is built with
// -fvisibility=hidden (see the nest file); the entry points are declared
// with `RXIEXT`, which carries API_EXPORT on every platform, so they stay
// exported.
//
// system/codecs/json keeps functions calling the commands of this library,
// but nothing native is held between calls, so there is nothing to release
// when it quits (no `c-quit:` in the specification).
//

#include "gen-yyjson.h"

u32 Yyjson_json_word = 0;


// Returns plain TRUE/FALSE, NOT an RXR_* code: RXR_FALSE is 3, which is
// truthy in C. The generated handler raises an error on FALSE, so the import fails.
int Yyjson_Init(void)
{
	Yyjson_json_word = AS_WORD("json");
	Yyjson_Init_Commands();
	return Yyjson_json_word != 0;
}