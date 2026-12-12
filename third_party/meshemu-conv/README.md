# meshemu-conv (GPL-3.0)

The mesh-shader converter PascalVODKA ships in `meshemu\tools`, with one change: it converts on three quarters of
the processor's threads instead of one (`convert-threads.patch`). A GTX 10 card has no mesh shaders, and what is not
converted yet is not drawn, so with the original most of the world and its people are missing for a long time on a
first run.

- Source: <https://github.com/cicicitroen/pascal-gtx10>, `meshemu/conv` at commit `c9ebe03`, plus the patch here.
- Build: `cargo build --release --target x86_64-pc-windows-msvc` in `meshemu/conv`.
- `MESHEMU_JOBS=n` sets the number of threads.

Hleb puts it in place of the original only when that file is exactly the one it was tested against (by SHA-256,
`QuickenConverter` in `src/launcher/emuupdate.inc`). The original stays beside it as `meshemu-conv.original.exe`.
