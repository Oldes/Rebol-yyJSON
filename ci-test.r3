Rebol [
	Title:   "Rebol/YYJSON extension CI test"
	Needs:   3.22.21
	Purpose: {
		Checks the commands, the registered codec, and - where the host
		still has codec-json.reb - that both give the same results.

		Usage:
			r3 ci-test.r3            ;; full run
			r3 ci-test.r3 --quick    ;; skips the recycle loop

		Exits with 1 if any assertion failed, so it can gate CI.
	}
]

print ["Running test on Rebol build:" mold to-block system/build]
system/options/quiet: false
system/options/log/rebol: 4

if CI?: any [
	"true" = get-env "CI"
	"true" = get-env "GITHUB_ACTIONS"
	"true" = get-env "TRAVIS"
	"true" = get-env "CIRCLECI"
	"true" = get-env "GITLAB_CI"
][
	system/options/modules: dirize to-rebol-file any [
		get-env 'REBOL_MODULES_DIR
		what-dir
	]
]

if all [not CI?  modules-dir: get-env 'REBOL_MODULES_DIR][
	system/options/modules: dirize to-rebol-file modules-dir
]

;; The reference: codec-json.reb as a module. Imported before the extension,
;; which replaces system/codecs/json, but the module itself stays usable.
ref: attempt [import 'json]

ext: import 'yyjson

print as-yellow "Content of the module..."
? ext

;;=============================================================================
;; Minimal self-contained harness
;;=============================================================================

test-count: 0
fail-count: 0
skip-count: 0
failed: copy []

group: func ["Starts a named group of tests" name [string!]][
	print ajoin [lf as-yellow "== " as-yellow name]
]

;; NOTE: plain `func` with explicit locals - `function` would collect the
;; counter set-words as locals and the totals would never move.
;;
;; A test block must EVALUATE to true; anything else counts as a failure and
;; is printed as the detail, so a check can hand back a string saying what
;; went wrong. Never use `return` inside one.
--test--: func [
	"Passes when the code block evaluates to true"
	name [string!]
	code [block!]
	/local result
][
	test-count: test-count + 1
	result: try code
	case [
		error? :result [
			fail-count: fail-count + 1
			append failed name
			print [as-red "[FAIL]" name]
			print [as-red "      " mold/flat :result]
		]
		:result = true [
			print [as-green "[ ok ]" name]
		]
		true [
			fail-count: fail-count + 1
			append failed name
			print [as-red "[FAIL]" name "=>" mold/flat/part :result 80]
		]
	]
	:result
]

--skip--: func ["Counts a test which cannot run here" name [string!]][
	skip-count: skip-count + 1
	print [as-purple "[skip]" name]
]

--rejects--: func [
	"Checks that the code is refused with an error"
	label [string!]
	code  [block!]
][
	--test-- ajoin [label " is refused"] compose/only [error? try (code)]
]

is?: func ["Compares a value with the expected one" value expected][
	any [:value == :expected  ajoin ["got " mold/flat/all :value]]
]

summary: does [
	print ajoin [lf as-yellow "-----------------------------------------------------------------------------"]
	print [
		"tests:" test-count
		as-green ajoin ["passed: " test-count - fail-count - skip-count]
		either fail-count > 0 [as-red ajoin ["failed: " fail-count]][ajoin ["failed: " fail-count]]
		as-purple ajoin ["skipped: " skip-count]
	]
	if fail-count > 0 [
		print as-red ajoin ["^/Failed tests:^/  " mold/flat failed]
	]
	print ""
	quit/return either fail-count > 0 [1][0]
]

args: system/options/args
quick?: did find args "--quick"
if find args "--torture" [recycle/torture]

load-json: :ext/load-json
to-json:   :ext/to-json

;; Nested `n` levels deep: [[[...]]]
nested: func [n [integer!] /local s][
	s: append/dup copy "" #"[" n
	append/dup s #"]" n
]

;;=============================================================================
group "Module surface"
;;=============================================================================

--test-- "module imported"                  [module? ext]
--test-- "the generated _init is hidden"    [none? in ext '_init]
--test-- "load-json is a command"           [any-function? :ext/load-json]
--test-- "to-json is a command"             [any-function? :ext/to-json]

;;=============================================================================
group "Codec registration"
;;=============================================================================

--test-- "the codec is in system/codecs"    [object? codec: select system/codecs 'json]
--test-- "the codec name"                   [is? codec/name 'json]
--test-- "the codec suffixes"               [is? codec/suffixes [%.json]]
--test-- "the suffix is registered"         [is? select system/catalog/file-types %.json 'json]
;; codec-json.reb fails with a `user` error; this one with codec-failed.
--test-- "the codec is this extension's"    [
	e: try [decode 'json "[1,"]
	all [error? e  e/id = 'codec-failed]
]

;;=============================================================================
group "Decoding: literals and numbers"
;;=============================================================================

--test-- "null"            [none? load-json "null"]
--test-- "true"            [is? load-json "true" true]
--test-- "false"           [is? load-json "false" false]
--test-- "whitespace"      [is? load-json " ^-^/^M1^/ " 1]
--test-- "integer"         [is? load-json "123" 123]
--test-- "negative zero"   [is? load-json "-0" 0]
--test-- "max integer"     [is? load-json "9223372036854775807" 9223372036854775807]
--test-- "min integer"     [is? load-json "-9223372036854775808" -9223372036854775808]
--test-- "decimal"         [is? load-json "1.5" 1.5]
--test-- "exponent"        [is? load-json "1e3" 1000.0]
--test-- "negative exponent" [is? load-json "25E-1" 2.5]

--rejects-- "an integer above 63 bits" [load-json "9223372036854775808"]
--rejects-- "an integer below 63 bits" [load-json "-9223372036854775809"]
--rejects-- "an integer above 64 bits" [load-json "18446744073709551616"]
--rejects-- "a real beyond a double"   [load-json "1e400"]

;;=============================================================================
group "Decoding: strings"
;;=============================================================================

--test-- "plain"           [is? load-json {"abc"} "abc"]
--test-- "empty"           [is? load-json {""} ""]
--test-- "escapes"         [is? load-json {"\"\\\/\b\f\n\r\t"} {"\/^H^L^/^M^-}]
--test-- "unicode escapes" [is? load-json {"\u0041\u00e9\u20ac"} "Aé€"]
--test-- "surrogate pair"  [is? load-json {"\ud83d\ude00"} "😀"]
--test-- "raw UTF-8"       [is? load-json {"é€😀"} "é€😀"]
--test-- "NUL"             [is? load-json {"a\u0000b"} "a^@b"]
;; Lone surrogates cannot be stored in a Rebol string.
--test-- "lone high surrogate"            [is? load-json {"\ud800"} "^(FFFD)"]
--test-- "lone low surrogate"             [is? load-json {"\udc00x"} "^(FFFD)x"]
--test-- "high surrogate before a char"   [is? load-json {"\ud800\u0041"} "^(FFFD)A"]
--test-- "escaped backslash is not an escape" [is? load-json {"\\ud800"} "\ud800"]

;;=============================================================================
group "Decoding: arrays and objects"
;;=============================================================================

--test-- "empty array"     [is? load-json "[]" []]
--test-- "array"           [is? load-json {[1,"a",null,[true]]} reduce [1 "a" none reduce [true]]]
--test-- "empty object"    [all [map? m: load-json "{}"  empty? m]]
--test-- "object"          [all [map? m: load-json {{"a":1,"b":[2]}}  m/a = 1  m/b = [2]]]
--test-- "nested object"   [is? select select load-json {{"a":{"b":{"c":3}}}} 'a 'b #[c: 3]]
--test-- "a null value is kept" [
	m: load-json {{"a":null}}
	all [1 = length? m  none? m/a]
]
--test-- "a later duplicate key wins" [
	m: load-json {{"a":1,"b":2,"a":3}}
	all [2 = length? m  m/a = 3]
]
--test-- "keys differing in case stay two keys" [is? length? load-json {{"a":1,"A":2}} 2]
--test-- "a word-like key is a word"    [is? first words-of load-json {{"abc":1}} 'abc]
--test-- "a key with a space is a string" [is? select load-json {{"a b":1}} "a b" 1]
--test-- "a number-like key is a string"  [
	m: load-json {{"1":1,"+1":2,"-1":3,".5":4}}
	all [4 = length? m  1 = select m "1"  2 = select m "+1"  3 = select m "-1"  4 = select m ".5"]
]
;; codec-json.reb turns " b" into the word `b` (`to word!` trims).
--test-- "a key with spaces around keeps them" [is? select load-json {{" b ":1}} " b " 1]
--test-- "an empty key"    [is? select load-json {{"":1}} "" 1]

--test-- "binary input"    [is? load-json to binary! {{"é":[1]}} #[é: [1]]]
--test-- "string at an index" [is? load-json skip "xx[3]" 2 [3]]
--test-- "binary at an index" [is? load-json skip to binary! "xx[3]" 2 [3]]

--test-- "1000 levels deep"   [block? load-json nested 1000]
--rejects-- "2000 levels deep" [load-json nested 2000]

;;=============================================================================
group "Decoding: invalid input"
;;=============================================================================

foreach bad [
	"" " " "[1," "[1,]" "{'a':1}" {{"a"}} "[1]x" "01" "1." ".1" "+1"
	"NaN" "Infinity" "tru" {"abc} {"\x"} {"\u12"} "/*c*/1" {"a^/b"}
][
	--rejects-- mold bad compose [load-json (bad)]
]
--test-- "the error is access/codec-failed" [
	e: try [load-json "[1,"]
	all [error? e  e/type = 'access  e/id = 'codec-failed  e/arg1 = 'json]
]
--test-- "the error says where" [
	e: try [load-json "[1, x]"]
	did find e/arg2 "at byte 4"
]

;;=============================================================================
group "Encoding"
;;=============================================================================

--test-- "none"         [is? to-json none "null"]
--test-- "logic"        [is? to-json reduce [true false] "[true,false]"]
--test-- "integer"      [is? to-json -9223372036854775808 "-9223372036854775808"]
--test-- "decimal"      [is? to-json 1.0 "1.0"]
--test-- "percent"      [is? to-json 50% "0.5"]
;; Decimals in the shortest form which reads back the same value.
--test-- "large decimal" [is? to-json 1e20 "100000000000000000000.0"]
--test-- "huge decimal"  [is? to-json 1.5e300 "1.5e300"]
--test-- "small decimal" [is? to-json 1e-7 "1e-7"]
--test-- "negative zero decimal" [is? to-json -0.0 "-0.0"]
--test-- "a decimal reads back the same" [d: 0.1 + 0.2  is? load-json to-json d d]
--rejects-- "infinity" [to-json load "1.#INF"]
--rejects-- "NaN"      [to-json load "1.#NaN"]
--test-- "char"         [is? to-json #"é" {"é"}]
--test-- "binary"       [is? to-json #{000102FF} {"AAEC/w=="}]
--test-- "binary at an index" [is? to-json next #{000102} {"AQI="}]
--test-- "string escapes"  [is? to-json {"\/^H^L^/^M^-^A^(7F)} {"\"\\/\b\f\n\r\t\u0001^(7F)"}]
--test-- "string at an index" [is? to-json next "abc" {"bc"}]
--test-- "non-ASCII stays UTF-8" [is? to-json "é😀" {"é😀"}]
--test-- "/ascii"       [is? to-json/ascii "é€😀" {"\u00E9\u20AC\uD83D\uDE00"}]
--test-- "/ascii 2, 3 and 4 byte, then ASCII" [is? to-json/ascii "é€😀x" {"\u00E9\u20AC\uD83D\uDE00x"}]
--test-- "/ascii in a key" [is? to-json/ascii #["é" 1] {{"\u00E9":1}}]
--test-- "file"         [is? to-json %a.txt {"a.txt"}]
--test-- "tag"          [is? to-json <b> {"<b>"}]
--test-- "word"         [is? to-json 'w {"w"}]
--test-- "lit-word"     [is? to-json quote 'w {"'w"}]
--test-- "date"         [is? to-json 1-Jan-2000 {"1-Jan-2000"}]
--test-- "tuple"        [is? to-json 1.2.3 {"1.2.3"}]
--test-- "block"        [is? to-json [1 [2 []]] "[1,[2,[]]]"]
--test-- "block at an index" [is? to-json next [1 2] "[2]"]
--test-- "path"         [is? to-json 'a/b {["a","b"]}]
--test-- "map"          [is? to-json #[a: 1 "b c" 2] {{"a":1,"b c":2}}]
--test-- "map keys"     [is? to-json #[%f 1 1 2 #"c" 3] {{"%f":1,"1":2,"c":3}}]
--test-- "map with a none value" [is? to-json make map! [a #(none)] {{"a":null}}]
--test-- "map with a removed key" [
	m: make map! [a 1 b 2]  remove/key m 'a
	is? to-json m {{"b":2}}
]
--test-- "map with all keys removed" [
	m: make map! [a 1]  remove/key m 'a
	is? to-json m "{}"
]
--test-- "object"       [is? to-json make object! [a: 1 b: "x" c: none] {{"a":1,"b":"x","c":null}}]
--test-- "empty object" [is? to-json make object! [] "{}"]
--test-- "/pretty" [
	is? to-json/pretty [1 [2] #[a: [] b: #[c: 3]]] "  " {[
  1,
  [
    2
  ],
  {
    "a": [],
    "b": {
      "c": 3
    }
  }
]}
]
;; Words come from Rebol by their canonical id, which forms with the
;; spelling seen first; `name` is made known in lower case here, so these
;; fail unless the exact spelling is asked for.
--test-- "the spelling of a map key"    [name: 1  is? to-json #[Name: 1] {{"Name":1}}]
--test-- "map keys differing in case"   [is? to-json make map! [a 1 A 2] {{"a":1,"A":2}}]
--test-- "the spelling of an object key" [is? to-json make object! [Name: 1] {{"Name":1}}]
--test-- "the spelling of a word value" [is? to-json [NAME] {["NAME"]}]
--test-- "the spelling of a word in an object field" [is? to-json make object! [a: 'NAME] {{"a":"NAME"}}]
--test-- "/pretty with a non-ASCII indent" [is? to-json/pretty [1] "→" "[^/→1^/]"]

;; codec-json.reb molds a function's source; that is not possible here.
--rejects-- "an object holding a function" [to-json make object! [f: does [1]]]
--rejects-- "a block holding itself" [b: copy []  append/only b b  to-json b]

;;=============================================================================
group "Round trips"
;;=============================================================================

foreach json [
	{{"Name":1}}
	{{"a":1,"A":2}}
	{[1,-2,"x",null,true,false,[],{}]}
	{{"a b":{"c":[{"d":"é\n😀"}]}}}
][
	--test-- json compose [is? to-json load-json (json) (json)]
]

;;=============================================================================
group "Same results as codec-json.reb"
;;=============================================================================

either none? ref [
	--skip-- "codec-json.reb is not in this host"
][
	foreach json [
		"null" "true" "-0" "1.5e2" "123456789012" {"a\"b\\c\/d\b\f\n\r\t"}
		{"\u00e9\ud83d\ude00"} {"\ud800\u0041"} "[]" "{}" {[1,"a",null,[2,{}]]}
		{{"a":1,"A":2,"a b":3,"+1":4,"-a":5,"a.b":6,"é":7}} {{"x":{"y":{"z":null}}}}
	][
		--test-- ajoin ["load-json " json] compose [is? mold/all load-json (json) mold/all ref/load-json (json)]
	]
	foreach value reduce [
		none true 0 -2 1.5 0.1 50% #"a" "a^"b" "tab^-nl^/" "é😀" #{0102FF}
		[1 [2 [3]]] #[a: 1 b: "x"] %file.txt http://x.y <b> 'word 1-Jan-2000 1.2.3 1x2 $1
		make object! [a: 1 b: [2 3] c: #[d: none]]
	][
		--test-- ajoin ["to-json " mold/flat :value] compose/only [is? to-json quote (:value) ref/to-json quote (:value)]
		--test-- ajoin ["to-json/pretty " mold/flat :value] compose/only [is? to-json/pretty quote (:value) "^-" ref/to-json/pretty quote (:value) "^-"]
		--test-- ajoin ["to-json/ascii " mold/flat :value] compose/only [is? to-json/ascii quote (:value) ref/to-json/ascii quote (:value)]
	]
]

;;=============================================================================
group "The codec"
;;=============================================================================

--test-- "decode 'json a string"  [is? decode 'json {{"a":[1]}} #[a: [1]]]
--test-- "decode 'json a binary"  [is? decode 'json to binary! "[1]" [1]]
--test-- "encode 'json"           [is? encode 'json [1 "a"] {[1,"a"]}]
--test-- "load a .json file" [
	file: %yyjson-ci-test.json
	write file {{"a":[1,2]}}
	m: load file
	delete file
	is? m #[a: [1 2]]
]

;;=============================================================================
group "Repeated use and recycling"
;;=============================================================================

either quick? [
	--skip-- "200 round trips with a recycle between them (--quick)"
][
	--test-- "200 round trips with a recycle between them" [
		data: copy []
		repeat i 1000 [append data make map! reduce ['id i 'name join "n" i 'tags reduce ["a" "é" i * 1.5]]]
		json: to-json data
		loop 200 [
			data2: load-json json
			recycle
		]
		is? to-json data2 json
	]
]

summary
