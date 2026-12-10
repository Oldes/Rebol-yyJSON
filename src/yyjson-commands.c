//
// Project: Rebol/yyJSON extension
// SPDX-License-Identifier: MIT
// ===========================================================================
// LOAD-JSON and TO-JSON.
//
// Decoding parses the whole text with yyjson first and then builds the Rebol
// values from yyjson's immutable document in one pass. Encoding writes
// straight into the Rebol string being returned; going through yyjson's
// mutable document and writer would copy every value twice more. Only its
// number writer is used, which is several times faster than snprintf.
//
// GC: neither command evaluates Rebol code, so the collector cannot run
// while they build their series (see "When the GC can run" in the extension
// API documentation). Nothing here needs RL_Protect_GC.
//

#include "gen-yyjson.h"

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#include "yyjson-config.h"
#include "yyjson.h"

// Both directions recurse on nesting. Deeper input is refused instead of
// risking the C stack; in TO-JSON this also stops a block holding itself.
#define JSON_MAX_DEPTH 1024

#define IS_ANY_WORD(t) ((t) >= RXT_WORD && (t) <= RXT_ISSUE)

// Length of the input shown in a decoding error, like codec-json.reb.
#define JSON_NEAR_LEN 40

typedef struct {
	char msg[256];  // error message, valid when a function returned FALSE
} JSON_DEC;

typedef struct {
	REBSER       *out;        // the result
	REBSER       *tmp;        // scratch for formed and molded values
	const REBYTE *indent;     // /pretty indentation, NULL when not pretty
	REBLEN        indent_len;
	int           level;      // current indentation level
	REBOOL        ascii;      // escape everything above 127
	REBOOL        utf8;       // the result holds non-ASCII bytes
	const char   *err;        // error message, valid when a function returned FALSE
} JSON_ENC;

static const char *ERR_ENC_DEPTH  = "JSON nesting too deep (or a value holding itself)";
static const char *ERR_ENC_TYPE   = "Value of this type cannot be converted to JSON";
static const char *ERR_ENC_FORM   = "Value could not be formed";
static const char *ERR_ENC_NUMBER = "Infinity and NaN cannot be converted to JSON";
static const char *ERR_DEC_DEPTH  = "JSON nesting too deep";


//== shared helpers ===========================================================

static REBOOL Is_ASCII(const REBYTE *bp, size_t len)
{
	for (; len > 0; len--, bp++) if (*bp & 0x80) return FALSE;
	return TRUE;
}

// A new string! holding a copy of `len` bytes of valid UTF-8.
static REBSER *Make_UTF8_String(const REBYTE *bp, REBLEN len)
{
	REBSER *ser = RL_MAKE_STRING(len, FALSE);
	memcpy(SERIES_DATA(ser), bp, len);
	SERIES_TAIL(ser) = len;
	SERIES_DATA(ser)[len] = 0;
	if (!Is_ASCII(bp, len)) UTF8_SERIES(ser);
	return ser;
}

// Raises access/codec-failed, the error codec-json.reb raises, which forms
// as: codec json failed: "<msg>"
static int Return_Codec_Error(RXIFRM *frm, const char *msg)
{
	RXIARG args[3];

	CLEARS(&args);
	RXI_COUNT(args)   = 2;
	RXI_TYPE(args, 1) = RXT_WORD;
	args[1].int32a    = (i32)Yyjson_json_word;
	RXI_TYPE(args, 2) = RXT_STRING;
	args[2].series    = Make_UTF8_String(cb_cast(msg), (REBLEN)strlen(msg));
	args[2].index     = 0;

	if (!RL_MAKE_ERROR(&RXA_ARG(frm, 1), cb_cast("access"), cb_cast("codec-failed"), args)) {
		// The host reads this message after the command returned, so it
		// must not stay on the stack of the caller.
		static char fallback[256];
		snprintf(fallback, sizeof(fallback), "%s", msg);
		RETURN_ERROR(fallback);
	}
	RXA_TYPE(frm, 1) = RXT_ERROR;
	return RXR_ERROR_VALUE;
}


//== LOAD-JSON ================================================================

// Which ASCII bytes `to word!` refuses: 1 anywhere, 2 as the first byte.
// Measured on the interpreter rather than taken from the bitsets in
// codec-json.reb, which are stricter (`a^b` and `a'b` are words).
//
// Leading whitespace and control characters are refused here although
// `to word!` accepts them: it trims them away, so the key would not survive
// a round trip (codec-json.reb turns " b" into `b`).
//
// Not handled: the operator words (< <= <> > >= -> => / // %...). Such keys
// stay strings, while codec-json.reb makes words of them.
#define WB_ANY   1
#define WB_FIRST 2
static REBYTE Word_Bad[128];

static void Init_Word_Bad(void)
{
	const char *any = "\"#$%(),/:;<>@[\\]{}";
	const char *cp;
	int c;

	for (c = 0; c <= 0x20; c++) Word_Bad[c] = WB_ANY;
	Word_Bad[0x7F] = WB_ANY;
	for (cp = any; *cp; cp++) Word_Bad[(REBYTE)*cp] = WB_ANY;
	for (c = '0'; c <= '9'; c++) Word_Bad[c] = WB_FIRST;
	Word_Bad['\''] = WB_FIRST;
}

#define IS_DIGIT(c) ((c) >= '0' && (c) <= '9')

// TRUE when the key would load as a word with the same spelling, the test
// `try [to word! key]` makes in codec-json.reb.
static REBOOL Is_Word_Key(const REBYTE *bp, size_t len)
{
	size_t n;
	REBYTE c;

	if (len == 0) return FALSE;

	// Things which scan as numbers (1 +1 -1 .5 -.5) or as something else
	// than a word (`_` is none, and so are +_ -_ +' -' refused).
	c = bp[0];
	if (c == '_' && len == 1) return FALSE;
	if (c == '+' || c == '-') {
		if (len > 1 && (IS_DIGIT(bp[1]) || bp[1] == '_' || bp[1] == '\'')) return FALSE;
		if (len > 2 && bp[1] == '.' && IS_DIGIT(bp[2])) return FALSE;
	}
	else if (c == '.') {
		if (len > 1 && IS_DIGIT(bp[1])) return FALSE;
	}

	for (n = 0; n < len; n++) {
		c = bp[n];
		if (c < 0x80) {
			if (Word_Bad[c] & (n == 0 ? (WB_ANY | WB_FIRST) : WB_ANY)) return FALSE;
		}
		// Non-ASCII is accepted by `to word!`, except a BOM (U+FEFF). The
		// no-break space (U+00A0) is refused as well, because it is easily
		// trimmed - a string key is the safe answer when in doubt.
		else if (c == 0xEF && n + 2 < len && bp[n+1] == 0xBB && bp[n+2] == 0xBF) return FALSE;
		else if (c == 0xC2 && n + 1 < len && bp[n+1] == 0xA0) return FALSE;
	}
	return TRUE;
}

static REBOOL Decode_Value(JSON_DEC *dec, yyjson_val *val, RXIARG *out, int *type, int depth);

static REBOOL Decode_Array(JSON_DEC *dec, yyjson_val *arr, RXIARG *out, int depth)
{
	size_t      idx, max;
	yyjson_val *item;
	REBSER     *blk = RL_MAKE_BLOCK((u32)yyjson_arr_size(arr));
	RXIARG      val;
	int         type;

	yyjson_arr_foreach(arr, idx, max, item) {
		if (!Decode_Value(dec, item, &val, &type, depth + 1)) return FALSE;
		if (RL_SET_VALUE(blk, (u32)idx, val, type) < 0) {
			snprintf(dec->msg, sizeof(dec->msg), "RL_Set_Value refused a value");
			return FALSE;
		}
	}
	out->series = blk;
	out->index  = 0;
	return TRUE;
}

// A JSON object becomes a map!, filled case-sensitively like `make map!`
// does, so "a" and "A" stay two keys. A later duplicate key replaces the
// value of an earlier one, as it does in `make map!`.
static REBOOL Decode_Object(JSON_DEC *dec, yyjson_val *obj, RXIARG *out, int depth)
{
	size_t      idx, max, len;
	yyjson_val *key, *item;
	const char *str;
	REBSER     *map = RL_MAKE_MAP((u32)yyjson_obj_size(obj));
	RXIARG      k, v;
	int         ktype, vtype;

	yyjson_obj_foreach(obj, idx, max, key, item) {
		str = yyjson_get_str(key);
		len = yyjson_get_len(key);

		// yyjson strings are NUL terminated, and a word key holds no NUL
		// (Is_Word_Key refuses control characters), so `str` can be mapped
		// as it is.
		if (Is_Word_Key(cb_cast(str), len)) {
			k.int32a = (i32)RL_MAP_WORD(b_cast((char*)str));
			ktype    = RXT_WORD;
		} else {
			k.series = Make_UTF8_String(cb_cast(str), (REBLEN)len);
			k.index  = 0;
			ktype    = RXT_STRING;
		}
		if (!Decode_Value(dec, item, &v, &vtype, depth + 1)) return FALSE;
		if (RL_MAP_PUT(map, k, ktype, v, vtype, RXMF_CASE) < 0) {
			snprintf(dec->msg, sizeof(dec->msg), "RL_Map_Put refused key: %.*s", (int)MIN(len, 40), str);
			return FALSE;
		}
	}
	out->series = map;
	out->index  = 0;
	return TRUE;
}

static REBOOL Decode_Value(JSON_DEC *dec, yyjson_val *val, RXIARG *out, int *type, int depth)
{
	if (depth > JSON_MAX_DEPTH) {
		snprintf(dec->msg, sizeof(dec->msg), "%s", ERR_DEC_DEPTH);
		return FALSE;
	}

	switch (yyjson_get_type(val)) {
	case YYJSON_TYPE_NULL:
		*type = RXT_NONE;
		return TRUE;

	case YYJSON_TYPE_BOOL:
		out->int32a = yyjson_get_bool(val) ? 1 : 0;
		*type = RXT_LOGIC;
		return TRUE;

	case YYJSON_TYPE_NUM:
		if (yyjson_is_real(val)) {
			out->dec64 = yyjson_get_real(val);
			*type = RXT_DECIMAL;
		}
		else if (yyjson_is_sint(val)) {
			out->int64 = yyjson_get_sint(val);
			*type = RXT_INTEGER;
		}
		else {
			// A positive integer is read as unsigned. Rebol has no
			// unsigned 64-bit integer, so the top half is out of range -
			// `transcode` refuses it the same way.
			u64 u = yyjson_get_uint(val);
			if (u > (u64)MAX_I64) {
				snprintf(dec->msg, sizeof(dec->msg), "number out of range: %llu", (unsigned long long)u);
				return FALSE;
			}
			out->int64 = (i64)u;
			*type = RXT_INTEGER;
		}
		return TRUE;

	case YYJSON_TYPE_RAW:
		// Only YYJSON_READ_BIGNUM_AS_RAW makes these: integers beyond 64
		// bits and reals beyond a double. Rebol has no bignum (yet).
		snprintf(dec->msg, sizeof(dec->msg), "number out of range: %.*s",
			(int)MIN(yyjson_get_len(val), 64), yyjson_get_raw(val));
		return FALSE;

	case YYJSON_TYPE_STR:
		out->series = Make_UTF8_String(cb_cast(yyjson_get_str(val)), (REBLEN)yyjson_get_len(val));
		out->index  = 0;
		*type = RXT_STRING;
		return TRUE;

	case YYJSON_TYPE_ARR:
		*type = RXT_BLOCK;
		return Decode_Array(dec, val, out, depth);

	case YYJSON_TYPE_OBJ:
		*type = RXT_MAP;
		return Decode_Object(dec, val, out, depth);
	}

	snprintf(dec->msg, sizeof(dec->msg), "unexpected JSON value");
	return FALSE;
}

static int Hex4(const REBYTE *bp)
{
	int n, d, code = 0;
	for (n = 0; n < 4; n++) {
		d = bp[n];
		if      (d >= '0' && d <= '9') d -= '0';
		else if (d >= 'a' && d <= 'f') d -= 'a' - 10;
		else if (d >= 'A' && d <= 'F') d -= 'A' - 10;
		else return -1;
		code = (code << 4) | d;
	}
	return code;
}

// Replaces every lone surrogate escape (a \uD800-\uDBFF not followed by an
// escaped low surrogate, or a \uDC00-\uDFFF on its own) with \uFFFD, which
// is what codec-json.reb decodes them to. yyjson refuses them even with
// YYJSON_READ_ALLOW_INVALID_UNICODE. The replacement has the same length,
// so the positions in a later error message stay valid.
// Returns TRUE when something was replaced.
static REBOOL Fix_Lone_Surrogates(REBYTE *bp, size_t len)
{
	size_t i = 0;
	int    code, low;
	REBOOL fixed = FALSE;

	while (i < len) {
		if (bp[i] != '\\') { i++; continue; }
		if (i + 5 >= len || bp[i + 1] != 'u' || (code = Hex4(bp + i + 2)) < 0) {
			i += 2;  // any other escape, including an escaped backslash
			continue;
		}
		if (code >= 0xD800 && code <= 0xDBFF) {
			if (i + 11 < len && bp[i + 6] == '\\' && bp[i + 7] == 'u'
				&& (low = Hex4(bp + i + 8)) >= 0xDC00 && low <= 0xDFFF) {
				i += 12;  // a valid pair
				continue;
			}
		}
		else if (code < 0xDC00 || code > 0xDFFF) {
			i += 6;
			continue;
		}
		memcpy(bp + i + 2, "FFFD", 4);
		fixed = TRUE;
		i += 6;
	}
	return fixed;
}

// "Invalid JSON string (<reason>) at byte <n>. Near: <input>"
static void Format_Read_Error(JSON_DEC *dec, yyjson_read_err *err, const REBYTE *bp, size_t len)
{
	size_t pos  = MIN(err->pos, len);
	size_t show = MIN(len - pos, JSON_NEAR_LEN);

	if (show == 0) {
		snprintf(dec->msg, sizeof(dec->msg),
			"Invalid JSON string (%s) at byte %llu. Near: <end of input>",
			err->msg, (unsigned long long)pos);
		return;
	}
	// Do not cut a character in half - the message becomes a string!.
	while (show > 0 && pos + show < len && (bp[pos + show] & 0xC0) == 0x80) show--;
	snprintf(dec->msg, sizeof(dec->msg),
		"Invalid JSON string (%s) at byte %llu. Near: %.*s",
		err->msg, (unsigned long long)pos, (int)show, (const char*)bp + pos);
}

COMMAND cmd_yyjson_load_json(RXIFRM *frm, void *ctx)
{
	REBSER         *ser   = RXA_SERIES(frm, 1);
	REBCNT          index = RXA_INDEX(frm, 1);
	const REBYTE   *bp;
	size_t          len;
	yyjson_doc     *doc;
	yyjson_read_err err;
	JSON_DEC        dec;
	RXIARG          val;
	int             type;
	REBOOL          ok;

	if (RXA_TYPE(frm, 1) == RXT_BINARY) {
		REBCNT tail = (REBCNT)RL_SERIES(ser, RXI_SER_TAIL);
		bp  = (const REBYTE*)RL_SERIES(ser, RXI_SER_DATA) + index;
		len = index < tail ? tail - index : 0;
	} else {
		int n = RL_GET_UTF8_STRING(ser, index, (void**)&bp);
		len = n > 0 ? (size_t)n : 0;
	}

	// Strict RFC 8259: no comments, trailing commas, NaN... (the nest file
	// also compiles them out). The input is only read, not modified.
	doc = yyjson_read_opts((char*)bp, len, YYJSON_READ_BIGNUM_AS_RAW, NULL, &err);
	if (!doc && err.code == YYJSON_READ_ERROR_INVALID_STRING) {
		// Possibly a lone surrogate - retry on a repaired copy. The copy is
		// made only on this error path, so valid input is never copied.
		REBYTE *copy = (REBYTE*)malloc(len ? len : 1);
		if (copy) {
			memcpy(copy, bp, len);
			if (Fix_Lone_Surrogates(copy, len))
				doc = yyjson_read_opts((char*)copy, len, YYJSON_READ_BIGNUM_AS_RAW, NULL, &err);
			free(copy);  // yyjson copied the strings into the document
		}
	}
	if (!doc) {
		Format_Read_Error(&dec, &err, bp, len);
		return Return_Codec_Error(frm, dec.msg);
	}

	ok = Decode_Value(&dec, yyjson_doc_get_root(doc), &val, &type, 0);
	yyjson_doc_free(doc);
	if (!ok) return Return_Codec_Error(frm, dec.msg);

	RXA_ARG(frm, 1)  = val;
	RXA_TYPE(frm, 1) = type;
	return RXR_VALUE;
}


//== TO-JSON ==================================================================

static void Out_Bytes(JSON_ENC *enc, const void *src, REBLEN len)
{
	REBSER *ser = enc->out;

	if (len == 0) return;
	if (SERIES_FITS(ser, len)) {
		memcpy(SERIES_DATA(ser) + SERIES_TAIL(ser), src, len);
		SERIES_TAIL(ser) += len;
	} else {
		// Moves the tail by len (and may move the data), keeps the terminator.
		RL_EXPAND_SERIES(ser, SERIES_TAIL(ser), len);
		memcpy(SERIES_DATA(ser) + SERIES_TAIL(ser) - len, src, len);
	}
}

#define OUT_LIT(enc, lit) Out_Bytes(enc, lit, (REBLEN)(sizeof(lit) - 1))

static void Out_Char(JSON_ENC *enc, REBYTE c)
{
	Out_Bytes(enc, &c, 1);
}

static void Out_Indent(JSON_ENC *enc)
{
	int n;
	for (n = 0; n < enc->level; n++) Out_Bytes(enc, enc->indent, enc->indent_len);
}

// The layout of codec-json.reb's pretty output:
//   [            Open   - newline, one level deeper
//     1,         Next   - comma, newline
//     2          Close  - newline, one level back
//   ]
static void Out_Open(JSON_ENC *enc, REBYTE c)
{
	Out_Char(enc, c);
	if (enc->indent) { Out_Char(enc, '\n'); enc->level++; Out_Indent(enc); }
}

static void Out_Next(JSON_ENC *enc)
{
	Out_Char(enc, ',');
	if (enc->indent) { Out_Char(enc, '\n'); Out_Indent(enc); }
}

static void Out_Close(JSON_ENC *enc, REBYTE c)
{
	if (enc->indent) { Out_Char(enc, '\n'); enc->level--; Out_Indent(enc); }
	Out_Char(enc, c);
}

static const char Hex_Digits[] = "0123456789ABCDEF";

static void Out_U_Escape(JSON_ENC *enc, u32 code)
{
	REBYTE buf[6] = {'\\', 'u'};
	buf[2] = Hex_Digits[(code >> 12) & 0xF];
	buf[3] = Hex_Digits[(code >>  8) & 0xF];
	buf[4] = Hex_Digits[(code >>  4) & 0xF];
	buf[5] = Hex_Digits[ code        & 0xF];
	Out_Bytes(enc, buf, 6);
}

// What Out_String does with a byte: 0 copies it, ESC_SPECIAL escapes it,
// ESC_UTF8 copies it but marks the result as holding non-ASCII, ESC_UNI
// escapes the whole character as \uXXXX (with /ascii).
#define ESC_SPECIAL 1
#define ESC_UTF8    2
#define ESC_UNI     3
static REBYTE Esc_First[256];  // UTF-8 output, no non-ASCII seen yet
static REBYTE Esc_Utf8[256];   // UTF-8 output, already marked
static REBYTE Esc_Ascii[256];  // /ascii

static void Init_Escapes(void)
{
	int c;
	for (c = 0; c < 256; c++) {
		REBYTE e = (c < 0x20 || c == '"' || c == '\\') ? ESC_SPECIAL : 0;
		Esc_First[c] = c >= 0x80 ? ESC_UTF8 : e;
		Esc_Utf8[c]  = c >= 0x80 ? 0 : e;
		Esc_Ascii[c] = c >= 0x80 ? ESC_UNI : e;
	}
}

// A quoted JSON string from valid UTF-8. Escapes the quote, the backslash
// and control characters (the short forms where JSON has them), and with
// /ascii everything above 127 - as UTF-16 surrogate pairs outside the BMP.
static void Out_String(JSON_ENC *enc, const REBYTE *bp, REBLEN len)
{
	const REBYTE *tab = enc->ascii ? Esc_Ascii : (enc->utf8 ? Esc_Utf8 : Esc_First);
	REBLEN run = 0;  // start of the bytes not written yet
	REBLEN i   = 0;
	REBYTE c;
	REBCNT n;
	u32    code;

	Out_Char(enc, '"');
	for (;;) {
		while (i < len && !tab[bp[i]]) i++;
		if (i >= len) break;
		c = bp[i];

		switch (tab[c]) {
		case ESC_UTF8:
			// Marked once, then non-ASCII is copied like anything else.
			enc->utf8 = TRUE;
			tab = Esc_Utf8;
			i++;
			continue;

		case ESC_UNI:
			Out_Bytes(enc, bp + run, i - run);
			// `n` goes in as the bytes available and comes back as the
			// bytes left after the character.
			n = len - i;
			code = RL_DECODE_UTF8_CHAR(bp + i, &n);
			n = (len - i) - n;
			if (n == 0) n = 1;  // never stall on a broken sequence
			if (code > MAX_UNI) code = 0xFFFD;
			if (code > 0xFFFF) {
				code -= 0x10000;
				Out_U_Escape(enc, 0xD800 + (code >> 10));
				Out_U_Escape(enc, 0xDC00 + (code & 0x3FF));
			} else {
				Out_U_Escape(enc, code);
			}
			i  += n;
			run = i;
			continue;
		}

		Out_Bytes(enc, bp + run, i - run);
		switch (c) {
		case '"':  OUT_LIT(enc, "\\\""); break;
		case '\\': OUT_LIT(enc, "\\\\"); break;
		case '\b': OUT_LIT(enc, "\\b");  break;
		case '\f': OUT_LIT(enc, "\\f");  break;
		case '\n': OUT_LIT(enc, "\\n");  break;
		case '\r': OUT_LIT(enc, "\\r");  break;
		case '\t': OUT_LIT(enc, "\\t");  break;
		default:   Out_U_Escape(enc, c);
		}
		run = ++i;
	}
	Out_Bytes(enc, bp + run, i - run);
	Out_Char(enc, '"');
}

// A string value (or any other series holding text) from its index.
static void Out_Series_String(JSON_ENC *enc, REBSER *ser, REBCNT index)
{
	REBYTE *bp = NULL;
	int len = RL_GET_UTF8_STRING(ser, index, (void**)&bp);
	Out_String(enc, bp, len > 0 ? (REBLEN)len : 0);
}

// The value formed (or molded with RXF_MOLD), as a JSON string.
static REBOOL Out_Formed(JSON_ENC *enc, RXIARG val, int type, REBCNT flags)
{
	if (RL_FORM_VALUE(enc->tmp, val, type, 0, flags) < 0) {
		enc->err = ERR_ENC_FORM;
		return FALSE;
	}
	Out_String(enc, SERIES_DATA(enc->tmp), SERIES_TAIL(enc->tmp));
	return TRUE;
}

static const char Base64_Digits[] =
	"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// A binary as a base64 string, like `enbase/flat value 64`.
static void Out_Base64(JSON_ENC *enc, const REBYTE *bp, REBLEN len)
{
	REBYTE buf[4];
	u32    v;

	Out_Char(enc, '"');
	for (; len >= 3; len -= 3, bp += 3) {
		v = ((u32)bp[0] << 16) | ((u32)bp[1] << 8) | bp[2];
		buf[0] = Base64_Digits[(v >> 18) & 63];
		buf[1] = Base64_Digits[(v >> 12) & 63];
		buf[2] = Base64_Digits[(v >>  6) & 63];
		buf[3] = Base64_Digits[ v        & 63];
		Out_Bytes(enc, buf, 4);
	}
	if (len > 0) {
		v = (u32)bp[0] << 16;
		if (len > 1) v |= (u32)bp[1] << 8;
		buf[0] = Base64_Digits[(v >> 18) & 63];
		buf[1] = Base64_Digits[(v >> 12) & 63];
		buf[2] = len > 1 ? Base64_Digits[(v >> 6) & 63] : '=';
		buf[3] = '=';
		Out_Bytes(enc, buf, 4);
	}
	Out_Char(enc, '"');
}

// An object key: a string as it is, a word or char formed, anything else
// molded - the rules of emit-key-value in codec-json.reb.
static REBOOL Out_Key(JSON_ENC *enc, RXIARG key, int type)
{
	if (type == RXT_STRING) {
		Out_Series_String(enc, key.series, key.index);
		return TRUE;
	}
	if (IS_ANY_WORD(type) || type == RXT_CHAR)
		return Out_Formed(enc, key, type, 0);
	return Out_Formed(enc, key, type, RXF_MOLD);
}

static REBOOL Encode_Value(JSON_ENC *enc, RXIARG val, int type, int depth);

// RL_Get_Value gives words by their canonical id, which forms with the
// spelling seen first (`Name` may come out as `name`). The exact spelling
// is asked for separately.
static int Get_Value(REBSER *ser, REBCNT index, RXIARG *val)
{
	int type = RL_GET_VALUE(ser, index, val);
	if (IS_ANY_WORD(type)) {
		u32 sym = RL_GET_WORD_SYM(ser, index);
		if (sym) val->int32a = (i32)sym;
	}
	return type;
}

static REBOOL Encode_Member(JSON_ENC *enc, RXIARG key, int ktype, RXIARG val, int vtype, int depth)
{
	if (!Out_Key(enc, key, ktype)) return FALSE;
	if (enc->indent) OUT_LIT(enc, ": "); else Out_Char(enc, ':');
	return Encode_Value(enc, val, vtype, depth + 1);
}

static REBOOL Encode_Block(JSON_ENC *enc, REBSER *ser, REBCNT index, int depth)
{
	REBCNT tail = (REBCNT)RL_SERIES(ser, RXI_SER_TAIL);
	REBCNT n;
	RXIARG val;
	int    type;

	if (index >= tail) { OUT_LIT(enc, "[]"); return TRUE; }

	Out_Open(enc, '[');
	for (n = index; n < tail; n++) {
		if (n > index) Out_Next(enc);
		type = Get_Value(ser, n, &val);
		if (!Encode_Value(enc, val, type, depth + 1)) return FALSE;
	}
	Out_Close(enc, ']');
	return TRUE;
}

// A map's series holds key/value pairs, removed entries included. Those
// have a none value; a none value of a live key is told apart by looking
// the key up - case-sensitively and by its exact spelling, so it finds
// exactly this key and not another one differing only in case.
static REBOOL Encode_Map(JSON_ENC *enc, REBSER *map, int depth)
{
	REBCNT tail = (REBCNT)RL_SERIES(map, RXI_SER_TAIL);
	REBCNT n, count = 0;
	RXIARG key, val, tmp;
	int    ktype, vtype;

	for (n = 0; n + 1 < tail; n += 2) {
		ktype = Get_Value(map, n, &key);
		vtype = Get_Value(map, n + 1, &val);
		if (vtype == RXT_NONE && RL_MAP_GET(map, key, ktype, &tmp, RXMF_CASE) <= 0)
			continue;  // removed

		if (count++ == 0) Out_Open(enc, '{'); else Out_Next(enc);
		if (!Encode_Member(enc, key, ktype, val, vtype, depth)) return FALSE;
	}
	if (count == 0) OUT_LIT(enc, "{}");
	else Out_Close(enc, '}');
	return TRUE;
}

static REBOOL Encode_Object(JSON_ENC *enc, REBSER *obj, int depth)
{
	u32   *words = RL_WORDS_OF_OBJECT(obj);
	u32    n;
	RXIARG key, val;
	int    vtype;
	REBOOL ok = TRUE;

	if (!words || words[1] == 0) {
		free(words);
		OUT_LIT(enc, "{}");
		return TRUE;
	}
	for (n = 1; words[n]; n++) {
		if (n > 1) Out_Next(enc); else Out_Open(enc, '{');
		// RL_Words_Of_Object and RL_Get_Field_Sym count the fields alike.
		key.int32a = (i32)RL_GET_FIELD_SYM(obj, n);
		if (!key.int32a) key.int32a = (i32)words[n];
		vtype = RL_GET_FIELD(obj, words[n], &val);
		// The frame is a value series with field n's value at index n, so
		// RL_Get_Word_Sym gives the spelling of a word held by the field.
		if (IS_ANY_WORD(vtype)) {
			u32 sym = RL_GET_WORD_SYM(obj, n);
			if (sym) val.int32a = (i32)sym;
		}
		if (!(ok = Encode_Member(enc, key, RXT_WORD, val, vtype, depth))) break;
	}
	free(words);
	if (ok) Out_Close(enc, '}');
	return ok;
}

// An integer or a decimal (shortest form which reads back the same value).
static void Out_Number(JSON_ENC *enc, yyjson_val *num)
{
	char  buf[40];  // the size yyjson_write_number asks for
	char *end = yyjson_write_number(num, buf);
	if (end) Out_Bytes(enc, buf, (REBLEN)(end - buf));
}

static REBOOL Encode_Value(JSON_ENC *enc, RXIARG val, int type, int depth)
{
	REBYTE     utf[8];
	yyjson_val num;

	if (depth > JSON_MAX_DEPTH) {
		enc->err = ERR_ENC_DEPTH;
		return FALSE;
	}

	switch (type) {
	case RXT_NONE:
		OUT_LIT(enc, "null");
		return TRUE;

	case RXT_LOGIC:
		if (val.int32a) OUT_LIT(enc, "true"); else OUT_LIT(enc, "false");
		return TRUE;

	case RXT_INTEGER:
		CLEARS(&num);
		yyjson_set_sint(&num, val.int64);
		Out_Number(enc, &num);
		return TRUE;

	case RXT_PERCENT:  // as `to decimal!`, which is the stored value
	case RXT_DECIMAL:
		// yyjson would write Infinity and NaN, which are not JSON.
		if (!isfinite(val.dec64)) {
			enc->err = ERR_ENC_NUMBER;
			return FALSE;
		}
		CLEARS(&num);
		yyjson_set_real(&num, val.dec64);
		Out_Number(enc, &num);
		return TRUE;

	case RXT_CHAR:
		Out_String(enc, utf, RL_ENCODE_UTF8_CHAR(utf, (REBU32)val.int32a));
		return TRUE;

	case RXT_BINARY: {
		REBCNT tail = (REBCNT)RL_SERIES(val.series, RXI_SER_TAIL);
		REBYTE *bp  = (REBYTE*)RL_SERIES(val.series, RXI_SER_DATA);
		Out_Base64(enc, bp + val.index, val.index < tail ? tail - val.index : 0);
		return TRUE;
	}

	case RXT_STRING:
		Out_Series_String(enc, val.series, val.index);
		return TRUE;

	// The other strings formed: a file without the %, a tag with its <>.
	case RXT_FILE: case RXT_EMAIL: case RXT_REF: case RXT_URL: case RXT_TAG:
		return Out_Formed(enc, val, type, 0);

	case RXT_BLOCK: case RXT_PAREN: case RXT_HASH:
	case RXT_PATH: case RXT_SET_PATH: case RXT_GET_PATH: case RXT_LIT_PATH:
		return Encode_Block(enc, val.series, val.index, depth);

	case RXT_MAP:
		return Encode_Map(enc, val.series, depth);

	case RXT_OBJECT:
		return Encode_Object(enc, (REBSER*)val.addr, depth);

	case RXT_END:
	case RXT_UNSUPPORTED:
		// Functions and the like: codec-json.reb molds their source, which
		// is not possible through the extension API.
		enc->err = ERR_ENC_TYPE;
		return FALSE;
	}

	// Words, dates, tuples, pairs, money... molded, as codec-json.reb does.
	return Out_Formed(enc, val, type, RXF_MOLD);
}

COMMAND cmd_yyjson_to_json(RXIFRM *frm, void *ctx)
{
	JSON_ENC enc;

	CLEARS(&enc);
	enc.out = RL_MAKE_STRING(4000, FALSE);
	enc.tmp = RL_MAKE_STRING(64, FALSE);
	if (RXA_REF(frm, 2)) {
		REBYTE *bp = NULL;
		int len = RL_GET_UTF8_STRING(RXA_SERIES(frm, 3), RXA_INDEX(frm, 3), (void**)&bp);
		enc.indent     = bp;
		enc.indent_len = len > 0 ? (REBLEN)len : 0;
		if (!Is_ASCII(bp, enc.indent_len)) enc.utf8 = TRUE;
	}
	enc.ascii = RXA_REF(frm, 4) != 0;

	if (!Encode_Value(&enc, RXA_ARG(frm, 1), RXA_TYPE(frm, 1), 0))
		return Return_Codec_Error(frm, enc.err);

	SERIES_DATA(enc.out)[SERIES_TAIL(enc.out)] = 0;
	if (enc.utf8) UTF8_SERIES(enc.out);

	RXA_SERIES(frm, 1) = enc.out;
	RXA_INDEX(frm, 1)  = 0;
	RXA_TYPE(frm, 1)   = RXT_STRING;
	return RXR_VALUE;
}


//== init =====================================================================

// Called from Yyjson_Init.
void Yyjson_Init_Commands(void)
{
	Init_Word_Bad();
	Init_Escapes();
}
