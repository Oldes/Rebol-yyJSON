[![rebol-yyjson](https://github.com/user-attachments/assets/e50e209a-3459-472b-b2d1-8b7fa173a06c)](https://github.com/Oldes/Rebol-yyJSON)
[![Rebol-yyJSON CI](https://github.com/Oldes/Rebol-yyJSON/actions/workflows/main.yml/badge.svg)](https://github.com/Oldes/Rebol-yyJSON/actions/workflows/main.yml)
[![Gitter](https://badges.gitter.im/rebol3/community.svg)](https://app.gitter.im/#/room/#Rebol3:gitter.im)
[![Zulip](https://img.shields.io/badge/zulip-join_chat-brightgreen.svg)](https://rebol.zulipchat.com/)

# Rebol/yyJSON

A native JSON codec for [Rebol3](https://github.com/Oldes/Rebol3). Decoding uses
[yyjson](https://github.com/ibireme/yyjson); encoding writes straight into the
resulting Rebol string. On import it registers itself as `system/codecs/json`,
replacing the codec from `codec-json.reb`.

The module exports `load-json` and `to-json`, the same names `codec-json.reb`
exports. Both modules are delayed, so the one imported first provides them.

## Usage

Once the module is imported, `load` and `save` use it for `.json` files
directly:

```rebol
import 'yyjson

data: load %data.json
save %data.json data
```

The codec is reachable also by name, and the exported functions convert
JSON text in memory:

```rebol
decode 'json read %data.json
encode 'json data

data: load-json {{"name":"Rebol","tags":["a","b"],"n":null}}
;== #[name: "Rebol" tags: ["a" "b"] n: #(none)]

to-json data
;== {{"name":"Rebol","tags":["a","b"],"n":null}}

to-json/pretty [1 #[a: 2]] "  "
to-json/ascii "é"     ;== {"\u00E9"}
```

`load-json` also accepts a `binary!`, so `read` without `/string` needs no
conversion.

## Compatibility with codec-json.reb

The values produced are the same - JSON objects become `map!`s (keys which
are valid words become words, other keys strings), arrays blocks, numbers
integers or decimals, `null` is `none` - and `to-json` writes the same text,
including `/pretty` with any indentation string and `/ascii`, except for
decimals. The differences:

* Decimals are written in the shortest form which reads back the same value,
  by yyjson's number writer: `1e20` is `100000000000000000000.0` (the old
  encoder wrote `1.0e20`). Infinity and NaN are refused, as JSON has no
  way to write them (the old encoder wrote `1.#INF`, which is not JSON).
* Invalid JSON raises `access/codec-failed` (like a number out of range
  already did), with the position: `codec json failed: "Invalid JSON string
  (unexpected end of data) at byte 3. Near: <end of input>"`. The old decoder
  returned an unraised `user` error.
* A key is made a word only when the word keeps its exact spelling: `" b"` stays
  the string `" b"` (the old decoder made it `b`). The operator-like keys
  (`<`, `<=`, `->`, `/`...) stay strings as well.
* Nesting is limited to 1024 levels, in both directions. In `to-json` this also
  stops a block that holds itself, instead of a stack overflow.
* `to-json` refuses values which cannot cross the extension API, such as
  functions (the old encoder wrote their source as a string).

## Building

```
git clone https://github.com/Oldes/Rebol-yyJSON
siskin Rebol-yyJSON.nest -o /path/to/modules/yyjson.rebx yyjson-x64
r3 ci-test.r3
```

The extension needs Rebol 3.22.21 with the map API (`RL_Make_Map`,
`RL_Map_Put`, `RL_Map_Get`) and the word spelling API (`RL_Get_Word_Sym`,
`RL_Get_Field_Sym`); an older host refuses to load it.
