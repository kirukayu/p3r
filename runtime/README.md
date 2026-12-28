# The runtime

What starts in the game's place on the console: a fork of [Ounce2NX](https://github.com/traumzip/Ounce2NX) 0.1.4.1 by traumzip (MIT), with what this port adds. It loads the game's program, which [`engine/src/a57.rs`](../engine/src/a57.rs) has made ready for the old processor, and answers it as a Switch 2 would.

```
bash compiler/own.sh          the port's own shaders, from src/runtime/shaders_own (needs bin/uam.exe)
make -C runtime/app FRONT=game
bash runtime/npdm.sh          what the console wants to know about the title
```

`versions.txt` names the compiler and the libraries the port was tested with; the workflow stops if it finds others.

In the comments, "sf123" is the number of a build and "exp123" that of a measurement on the console; "notes/..." and "workshop/..." are the working papers behind them. They are not here: most of them quote the game's own shaders.
