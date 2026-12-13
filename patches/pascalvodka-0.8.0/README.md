# Fixes for PascalVODKA 0.8.0

40 fixes from LarpCity, Vodka and Gimzzy that [PascalVODKA](https://github.com/CheatoOfficial/pascalvodka) 0.8.0 does not have, merged by hand where its code differs.

**Not run in the game yet.** They apply cleanly to the commit below, the result compiles for Windows, and its unit tests pass under Wine, except two in larp-gpu that fail the same way without these patches. Hleb does not use them: it still downloads PascalVODKA's own releases.

Apply them to commit `501f43c4a21a677ea1c97deb7a05bd6b64a7df2c`:

```
git clone https://github.com/CheatoOfficial/pascalvodka
cd pascalvodka
git checkout 501f43c4a21a677ea1c97deb7a05bd6b64a7df2c
git am /path/to/patches/pascalvodka-0.8.0/*.patch
```

The code belongs to the authors of the linked pull requests and is under GPL-3.0. Patches 29 to 35 are larger speed and Wine changes; 1 to 28 can be used without them. Patch 40 changes three replacement shaders: the shader-replace folder of the build has to come along with the program.

| Patch | From | What it does |
| --- | --- | --- |
| 0001 | [skuza-oss 1048](https://github.com/skuza-oss/vodka/pull/1048) | fix(gpu): keep read-back submissions whole under send-ahead |
| 0002 | [skuza-oss 1188](https://github.com/skuza-oss/vodka/pull/1188) | fix(gpu): start a new line before appending keys after a torn one |
| 0003 | [skuza-oss 1118](https://github.com/skuza-oss/vodka/pull/1118) | Give the input back if something still reads held after F10 closes |
| 0004 | [skuza-oss 1125](https://github.com/skuza-oss/vodka/pull/1125) | mnk: let go of a mouse button the window never saw released |
| 0005 | [skuza-oss 1119](https://github.com/skuza-oss/vodka/pull/1119) | gpu: publish copy fence ordering after enqueue and skip repeated queue locks |
| 0006 | [skuza-oss 1163](https://github.com/skuza-oss/vodka/pull/1163) | gpu/shader: hold freed buffer slots in release builds and guard ResourceHeap t255 loads |
| 0007 | [skuza-oss 1209](https://github.com/skuza-oss/vodka/pull/1209) | fix(gpu): fix heapfeed direct stripe ordering, O(1) put_direct, and 1 KiB stripes |
| 0008 | [skuza-oss 1210](https://github.com/skuza-oss/vodka/pull/1210) | perf(gpu): raise LATE_MOST to 512 and disable EcoQoS throttling on lander/relay |
| 0009 | [skuza-oss 1146](https://github.com/skuza-oss/vodka/pull/1146) | larp-gpu: smaller whole buffers where reserved ones are off |
| 0010 | [skuza-oss 1066](https://github.com/skuza-oss/vodka/pull/1066) | fix(shader): keep constant reads through a heap slot inside the stride check when hoisting out of loops |
| 0011 | [skuza-oss 1197](https://github.com/skuza-oss/vodka/pull/1197) | shadows: run the sun's tiled shadow programs with paired lanes |
| 0012 | [skuza-oss 1090](https://github.com/skuza-oss/vodka/pull/1090) | bound the drawn-pipeline history to its newest keys |
| 0013 | [larpcity 1913](https://github.com/larpcity/larp/pull/1913) | skip a frame item the item table lacks (freeze at +0x2215C35) |
| 0014 | [larpcity 4703](https://github.com/larpcity/larp/pull/4703) | a take that finds the frame batch pool empty waits (crash at +0x8F67E7) |
| 0015 | [larpcity 6330](https://github.com/larpcity/larp/pull/6330) | under Wine, keep a view closed until its section is mapped |
| 0016 | [larpcity 6369](https://github.com/larpcity/larp/pull/6369) | bound every ray-tracing build by its range (NVIDIA Xid 13/109 under Wine) |
| 0017 | [skuza-oss 1143](https://github.com/skuza-oss/vodka/pull/1143) | reset FSR history after a missed upscale |
| 0018 | [larpcity 5414](https://github.com/larpcity/larp/pull/5414) | under Wine, leave memory that is no view writable when a run is guarded |
| 0019 | [larpcity 4042](https://github.com/larpcity/larp/pull/4042) | staging uploads in card-mapped memory under Wine |
| 0020 | [larpcity 5996](https://github.com/larpcity/larp/pull/5996) | wait for ray-tracing copies by name under Wine |
| 0021 | [larpcity 4991](https://github.com/larpcity/larp/pull/4991) | perf(loader): ask QueryWorkingSetEx before VirtualQuery in writable_end |
| 0022 | [larpcity 3522](https://github.com/larpcity/larp/pull/3522) | fix(loader): give write_if_changed a process-unique temp name |
| 0023 | [larpcity 2839](https://github.com/larpcity/larp/pull/2839) | the heap pass no longer names its own slots for the next pass |
| 0024 | [larpcity 6204](https://github.com/larpcity/larp/pull/6204) | keep updatable ray-tracing structures whole on NVIDIA under Wine |
| 0025 | [larpcity 3518](https://github.com/larpcity/larp/pull/3518) | guard cached shader blobs against null and wrong sizes |
| 0026 | [larpcity 4371](https://github.com/larpcity/larp/pull/4371) | a panicking streaming request fails alone and keeps its worker |
| 0027 | [larpcity 3438](https://github.com/larpcity/larp/pull/3438) | a kept view the title asks for again gets a second chance |
| 0028 | [larpcity 4942](https://github.com/larpcity/larp/pull/4942) | a descriptor heap that could not be made is tried again |
| 0029 | [larpcity 3700](https://github.com/larpcity/larp/pull/3700) | a texture heap with no room says so without walking its free pieces |
| 0030 | [larpcity 4230](https://github.com/larpcity/larp/pull/4230) | a list that kept the heap's ray-tracing structures does not walk them again |
| 0031 | [larpcity 6007](https://github.com/larpcity/larp/pull/6007) | Wine is recognised when its version exports are hidden |
| 0032 | [larpcity 6041](https://github.com/larpcity/larp/pull/6041) | the ray-tracing helper shaders compile with Wine's own compiler |
| 0033 | [larpcity 4195](https://github.com/larpcity/larp/pull/4195) | borderless fullscreen asks Wine for a true popup window |
| 0034 | [larpcity 5476](https://github.com/larpcity/larp/pull/5476) | a new heap for copies is made outside the lock other threads wait on |
| 0035 | [larpcity 1596](https://github.com/larpcity/larp/pull/1596) | many threads read the title's memory views at once |
| 0036 | [larpcity 6324](https://github.com/larpcity/larp/pull/6324) | zeros for root views and heap tables that are not set; vertex and index views cut to their copy |
| 0037 | [larpcity 6285](https://github.com/larpcity/larp/pull/6285) | deferred rectangle copies wait for the release of the piece they read |
| 0038 | [larpcity 3392](https://github.com/larpcity/larp/pull/3392) | many small writes in one piece of a buffer are compared once |
| 0039 | [larpcity 6364](https://github.com/larpcity/larp/pull/6364) (in part) | updates of a ray-tracing structure reuse the indices its build decoded |
| 0040 | [gimzzy 42](https://git.gtahub.st/gimzzy/GimzzyLarp/pulls/42) | ray-traced sun shadows test the alpha of leaves |
