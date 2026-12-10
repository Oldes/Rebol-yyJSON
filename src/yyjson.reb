REBOL [
	Title:   "Rebol yyJSON Codec Extension"
	Name:    yyjson
	Version: 0.13.0
	Needs:   3.22.21
	Author:  @Oldes
	License: MIT
	Url:     https://github.com/Oldes/Rebol-yyJSON
	Exports: [load-json to-json]
	Options: [delay]
	Purpose: {
		A native JSON codec: decoding with yyjson (https://github.com/ibireme/yyjson),
		encoding with a direct writer into a Rebol string. Registers itself
		as system/codecs/json, replacing the codec from codec-json.reb with
		the same results (see the README for the few deliberate differences).

		Data only - never evaluated. The C header (gen-yyjson.h) and the
		command table (gen-yyjson.c) are generated from this file by
		make-extension.r3.
	}
]

;; ---------------------------------------------------------------------------
;; Banner put on top of the generated files.
logo: {//   ____  __   __        ______        __
//  / __ \/ /__/ /__ ___ /_  __/__ ____/ /
// / /_/ / / _  / -_|_-<_ / / / -_) __/ _ \
// \____/_/\_,_/\__/___(@)_/  \__/\__/_// /
//  ~~~ oldes.huhuman at gmail.com ~~~ /_/
//
// Project: Rebol/yyJSON extension
// SPDX-License-Identifier: MIT
// =============================================================================
// NOTE: auto-generated file, do not modify!}

;; ---------------------------------------------------------------------------
;; Extra declarations the generated header must carry.
c-header: {
extern u32 Yyjson_json_word;   // `json`, the arg1 of access/codec-failed errors

void Yyjson_Init_Commands(void);
}

;; ---------------------------------------------------------------------------
;; Commands. Order is significant - it fixes the command indices.
;; The `_init` command is injected as the first one by the generator.
;;
;; Named like the functions of codec-json.reb, so code calling them through
;; the module needs no change.
commands: [
	load-json: [
		"Convert a JSON text to Rebol data"
		text [string! binary!] "The JSON text (binary is read as UTF-8)"
	]
	to-json: [
		"Convert Rebol data to a JSON string"
		data
		/pretty "Pretty format the output, using given indentation"
		 indent [string!]
		/ascii  "Force ASCII output (instead of UTF-8)"
	]
]

;; ---------------------------------------------------------------------------
;; Module body. Registers the commands as the `json` codec; the functions
;; have the same interface as the ones registered by codec-json.reb.
mezzanine: [
	register-codec [
		name:  'json
		type:  'text
		title: "JavaScript Object Notation (yyJSON)"
		suffixes: [%.json]

		encode: func [data [any-type!]][
			to-json data
		]
		decode: func [text [string! binary! file!]][
			if file? text [text: read text]
			load-json text
		]
	]
]
