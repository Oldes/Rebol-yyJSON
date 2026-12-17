Rebol [
	purpose: "Specification for the Rebol-yyJSON CI workflow"
]

name: "Rebol-yyJSON CI"
nest: %Rebol-yyJSON.nest
on: [
	push pull_request [branches: [main]]
]
jobs: [
	windows [runs-on: windows-2022 arch: [x64 x86 arm64]]
	linux   [arch: [x64 x86]]
	macos   [arch: [x64 arm64] if-rule: manual]
]
steps: [
	install "32bit gcc" [gcc-multilib g++-multilib] only linux
	build  "Rebol/yyJSON extension @ARCH@" %yyjson-@ARCH@.rebx %yyjson-@OS@-@ARCH@.rebx
	test   %ci-test.r3 skip [windows-arm64 linux-x86]
	upload %*.rebx*
]
