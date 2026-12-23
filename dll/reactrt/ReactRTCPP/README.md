# ReactRTCPP

The C++20 standard library for ReactRT components. MSVC builds of the tree compile with `/X`, so these
headers are the only standard library a target sees. GCC builds already have libstdc++ through `cppstl`,
and the `reactrtcpp` target forwards to it there.

## Using it

```cmake
add_library(foo MODULE ...)
set_module_type(foo win32dll UNICODE)
reactrtcpp_target(foo)          # C++20, exceptions, RTTI, links reactrtcpp
add_importlibs(foo msvcrt kernel32 ntdll)
```

Call `reactrtcpp_target` before `add_importlibs`: the library's `operator new` throws `bad_alloc`, and it
has to come ahead of msvcrt's, which returns null.

## Layout

| Path | Contents |
|---|---|
| `include/<name>` | standard headers under their standard names |
| `include/rtcpp/` | internal headers: `config.h`, `throw.h`, `integral.h`, `hash.h`, `allocator_arg.h` |
| `src/` | compiled parts (globbed, so a new file needs no CMake edit) |
| `test/` | `rtcpptest.exe`, runs on ReactOS and Windows |

## Runtime ABI

- `exception`, `bad_exception`, `bad_alloc`, `type_info`, `bad_cast` and `bad_typeid` are global classes
  with the members msvcrt exports, pulled into `std` with `using`. The compiler's RTTI and EH tables
  and cpprt are built against those classes.
- cpprt provides EH support, `type_info`'s vtable, `std::nothrow`, the nothrow `new` forms, sized scalar
  `delete` and `__std_terminate`. msvcrt provides plain `delete`. `src/new.cpp` adds the throwing,
  aligned and sized array forms and the new handler.
- The tree builds with `/Zc:threadSafeInit-`: function-local statics are not thread safe, so library
  code must not rely on them for anything shared between threads.
- Known runtime limits: `uncaught_exceptions()` is 0 or 1 (msvcrt only keeps a flag).

## Conventions

- Standard names exactly as C++20 spells them. Internal names start with `_Rt_` (types, functions,
  variables) and parameters/locals are `_Capitalized`, both reserved for the implementation, so user
  macros cannot break them.
- Every header starts with the license block, then `#pragma once`, then `<rtcpp/config.h>`.
- Public headers never include `windows.h`; anything that needs Win32 goes in `src/` behind a declared
  function.
- Throws go through the helpers in `rtcpp/throw.h`, defined out of line in `src/`, so headers work in
  translation units built without exceptions.
- Written from the standard. Do not copy from MS STL, libc++ or libstdc++.
- Style is the ReactOS one: 4 spaces, braces on their own lines, a single
  statement `if` without braces. A function with parameters puts the return type, the name and each
  parameter on separate lines. A trivial member with no parameters may stay on one line.
- Comments are short: one or two sentences when the code needs them. US English.

## Testing

- Build `rtcpptest` and run it. Add tests as `test/test_<family>.cpp` using `RTCPP_TEST` and
  `RTCPP_CHECK`.
- Every test file links into the same exe: keep helper types and functions in an unnamed namespace, or
  two files defining the same name break ODR without a diagnostic.

## Status

| Area | Headers | State |
|---|---|---|
| Language support | `cstddef` `limits` `new` `exception` `typeinfo` `initializer_list` `compare` `coroutine` `source_location` `type_traits` `concepts` `bit` `utility` | done, tested |
| C library | `cstdint` `climits` `cfloat` `cstdlib` `cstring` `cwchar` `cstdio` `cstdarg` `cassert` `cerrno` `cctype` `cwctype` `ctime` `csignal` `csetjmp` `clocale` `cinttypes` `cfenv` | done; msvcrt does not export the `fe*` functions yet |
| Vocabulary | `tuple` `optional` `variant` `any` `functional` | done, tested; searchers missing |
| Numerics and time | `ratio` `chrono` `cmath` `numbers` `charconv` `complex` | done, tested; no chrono time zones or formatting |
| Iterators, memory, strings | `iterator` `memory` `string_view` `string` `stdexcept` `system_error` `array` `span` | done, tested |
| Algorithms | `algorithm` `numeric` `execution` | done, tested |
| Containers | `vector` `deque` `list` `forward_list` `map` `set` `unordered_map` `unordered_set` `stack` `queue` `bitset` | done, tested; bitset stream operators missing |
| Concurrency | `atomic` `mutex` `shared_mutex` `condition_variable` `thread` `stop_token` `semaphore` `latch` `barrier` `future` | done, tested |
| Random | `random` | done, tested |
| Text and numerics | `format` `valarray` `memory_resource` | done, tested |
| Ranges | `ranges` `version` | done, tested; feature macros only come from `<version>` |
| I/O and locale | `ios` `iosfwd` `istream` `ostream` `iostream` `sstream` `fstream` `streambuf` `iomanip` `syncstream` `spanstream` `locale` `codecvt` `regex` `filesystem` | done, tested; message catalogs, POSIX regex submatch rules and symlink tests missing |
