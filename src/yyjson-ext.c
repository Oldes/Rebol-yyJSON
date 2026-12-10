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

#include "gen-yyjson.h"

#ifdef REB_EXT
// Standalone builds are their own binary and must supply the storage.
// Embedded builds use host-lib.c's definition, declared extern by reb-lib.h.
RL_LIB *RL;
#endif

static char *init_block = YYJSON_EXT_INIT_CODE;

u32 Yyjson_json_word = 0;


// Returns plain TRUE/FALSE, NOT an RXR_* code: RXR_FALSE is 3, which is
// truthy in C. The generated handler maps the result onto RXR_TRUE/RXR_FALSE.
int Yyjson_Init(void)
{
	Yyjson_json_word = AS_WORD("json");
	Yyjson_Init_Commands();
	return Yyjson_json_word != 0;
}


// yyjson is compiled into this library, so it is built with
// -fvisibility=hidden (see the nest file) and the entry points have to say
// that they are exported: on POSIX `RXIEXT` is a plain `extern`.
#ifdef TO_WINDOWS
#define EXT_ENTRY RXIEXT
#else
#define EXT_ENTRY RXIEXT API_EXPORT
#endif

#ifdef REB_EXT

/***********************************************************************
**  Standalone extension library
***********************************************************************/

EXT_ENTRY const char *RX_Init(int opts, RL_LIB *lib) {
	REBYTE ver[8];
	// RL_Make_Map, RL_Map_Put and RL_Map_Get are at the end of the table,
	// so an older host must be refused, not called past its end.
	if (!RL_LIB_OK(opts)) return 0;
	RL = lib;
	RL_VERSION(ver);

	if (MIN_REBOL_VERSION > VERSION(ver[1], ver[2], ver[3])) return 0;
	if (!CHECK_STRUCT_ALIGN) {
		trace("CHECK_STRUCT_ALIGN failed!");
		return 0;
	}
	return init_block;
}

// system/codecs/json keeps functions calling the commands of this library,
// but nothing native is held between calls, so there is nothing to release.
EXT_ENTRY int RX_Quit(int opts) {
	return 0;
}

// Reports the RL_API ABI this was built against, so `load-extension`
// can refuse an incompatible host. An absent symbol means ABI 0.
EXT_ENTRY int RX_Abi(void) {
	return RL_ABI_VERSION;
}

// Resolved by name, so the spelling is fixed. The bounds-checked
// dispatcher is generated into gen-yyjson.c.
EXT_ENTRY int RX_Call(int cmd, RXIFRM *frm, void *ctx) {
	return Yyjson_RX_Call(cmd, frm, ctx);
}

#endif
