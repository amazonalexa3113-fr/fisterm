# fisterm

a terminal this deadass minimalistic??

## about

fisterm is a terminal emulator project focused on providing a simple, functional terminal experience on linux

## features

- terminal window
- pseudo-terminal (PTY) support
- shell integration
- command execution
- true-color support
- unicode characters support (not just ANSI)
- that's it lmfao

## requirements

see [REQUIREMENT.md](REQUIREMENT.md).

## building

```bash
git clone https://github.com/amazonalexa3113-fr/fisterm.git
cd fisterm

cmake -S . -B build
cmake --build build -j$(nproc)

# or maybe use the file that compiles the app for you
./plscompCMake
```

## running

```bash
./build/fisterm
```

## project structure

```text
fisterm/
├── CMakeLists.txt
├── plscompCMake
├── plscompWINDOWS
├── README.md
├── REQUIREMENT.md
└── src
    ├── main.cpp
    ├── PTY.cpp
    ├── PTY.hpp
    ├── Renderer.cpp
    ├── Renderer.hpp
    ├── Terminal.cpp
    └── Terminal.hpp
```

# HOW TO MODIFY THE FADE IN/OUT DURATION

edit the file `src/Renderer.hpp` and look for 

```cpp
public:
    static constexpr Uint32 FADE_IN_MS = 100; // fade in duration in milleseconds
    static constexpr Uint32 FADE_OUT_MS = 300; // fade out duration in milleseconds
```

modify only the number at the end of the line, and ur good :D
