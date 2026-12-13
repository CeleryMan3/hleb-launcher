# meshemu-conv (GPL-3.0)

The mesh-shader converter PascalVODKA ships in `meshemu\tools`, with three changes. It converts on three quarters of
the processor's threads instead of one (`convert-threads.patch`). A GTX 10 card has no mesh shaders, and what is not
converted yet is not drawn, so with the original most of the world and its people are missing for a long time on a
first run.

It also reads the cache's file list once and looks only at pairs that are not converted yet. The emulator starts the
converter again for every few new pairs while the game is played, and the original then checks every old pair's files
(18,000 pairs: 8 seconds of many threads each time here, now under 2 seconds of about one).

Two small files beside `tools\` let a launcher follow it. `convert-progress.txt` says what is left (`<left> <of>`, or
`reading` while the list is made). `convert-jobs.txt`, when there, is the number of threads that may work right now,
read again all the time: Hleb removes it while the game loads and writes 2 once the game is played.

- Source: <https://github.com/cicicitroen/pascal-gtx10>, `meshemu/conv` at commit `c9ebe03`, plus the patch here.
- Build: `cargo build --release --target x86_64-pc-windows-msvc` in `meshemu/conv`.
- `MESHEMU_JOBS=n` sets the number of threads.

Hleb puts it in place of the original only when that file is exactly the one it was tested against (by SHA-256,
`QuickenConverter` in `src/launcher/emuupdate.inc`). The original stays beside it as `meshemu-conv.original.exe`.
