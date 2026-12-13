# Changes for PascalVODKA 0.8.1

Two small patches for [PascalVODKA](https://github.com/CheatoOfficial/pascalvodka) v0.8.1 (`38f857fd`) and one for the `d3d12.dll` that lets GTX 10 cards draw mesh shaders ([pascal-gtx10](https://github.com/cicicitroen/pascal-gtx10), `c9ebe03a`). They apply with `git apply`. Hleb does not use them: it still downloads PascalVODKA's own releases.

**Run only on an RTX 5070 Ti under Wine, with the card treated as a GTX 1080 Ti. Not yet run on a real GTX 10 card or on Windows.**

| Patch | What it does | State |
| --- | --- | --- |
| 0001 | Makes the game's 27 static samplers first, in a fixed order, on NVIDIA under Wine too. NVIDIA's driver files large compute shaders under a name that depends on that order, so about 900 were compiled again at every start. | Helps in part: about 450 to 570 are still compiled again. |
| 0002 | A read or write that faults on memory that allows it a moment later is tried again (200 times at most) instead of ending the game, and is logged. | Written after one crash under GE-Proton. That crash has not come back, and the patch has not had to act yet. |
| gtx10-d3d12-0001 | Keeps the pipelines made for GTX 10 cards in `meshemu\pso`, one file each, checked by SHA-256, 1 GB at most (`meshemu\pso-cache.txt`: size in MB, 0 turns it off). | 1,865 of 1,865 were reused at the last start. |

The code is under GPL-3.0, like the projects it changes.
