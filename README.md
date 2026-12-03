# pomodoro

*Pomodoro* is Italian for "tomato", a nod to TOML. It is pronounced
**poh-moh-DAW-roh** (IPA /pomoˈdɔːro/): the stress falls on the third
syllable, whose "o" is open, like the vowel in "law".

A small, fast, exception-free TOML 1.1 parser and emitter for C++20, in two
headers, written to be vendored into Node.js (and anything else with the same
constraints). It follows the design of [igname](../igname), the YAML parser
written for the same purpose.

* **Event based.** pomodoro reports the document to a handler passed as a
  template parameter. It never builds a tree of its own, so a binding can
  create its native values (for example V8 objects) directly from the events.
* **Spec compliant.** Passes all 720 cases of
  [toml-test](https://github.com/toml-lang/toml-test) for TOML 1.1.0, both
  valid and invalid ones.
* **Fast.** Parses at roughly 330-1,700 MiB/s on typical inputs, 6-9 times
  faster than toml++, with at most about 130 heap allocations for an 8 MiB
  document (see [Benchmarks](#benchmarks)).
* **Emitter included.** A streaming emitter writes TOML from calls such as
  `BeginTable()` and `String()`. Whatever a valid call sequence produces reads
  back as the same values.
* **Small.** About 2,600 lines for both headers, against about 19,400 for
  toml++ and 18,400 for toml11.
* **Embeddable.** No exceptions, no RTTI, no global state, and no copy of the
  input. Optional use of [simdutf](https://github.com/simdutf/simdutf) and
  [fast_float](https://github.com/fastfloat/fast_float).

## Usage

```cpp
#include <pomodoro/pomodoro.hpp>

struct Handler : pomodoro::BaseHandler {
  bool OnStart(bool ascii);
  bool OnTable(const pomodoro::Place& place, pomodoro::Id id);
  bool OnArray(const pomodoro::Place& place, pomodoro::Id id);
  bool OnArrayEnd(pomodoro::Id id);
  bool OnString(const pomodoro::Place& place, std::string_view value);
  bool OnInteger(const pomodoro::Place& place, int64_t value);
  bool OnFloat(const pomodoro::Place& place, double value);
  bool OnBool(const pomodoro::Place& place, bool value);
  bool OnDatetime(const pomodoro::Place& place, const pomodoro::Datetime& v);
};

Handler handler;
pomodoro::Result result = pomodoro::Parse(input, handler);
if (!result) {
  // result.error, result.message, result.line, result.column
}
```

Handlers derive from `pomodoro::BaseHandler` and shadow the methods they need
(dispatch is static). Returning `false` from any method stops parsing with
`Error::kAborted`.

* `OnStart(ascii)` comes first, once the input has been checked. When
  `ascii` is true, every key and string that is a slice of the input is
  ASCII, so a binding can create one-byte strings without scanning them.
  (Strings with escapes may still decode to non-ASCII characters.)
* `OnArrayEnd(id)` says an inline array is complete, so a binding can
  collect its elements and create the array in one step. Arrays of tables
  can grow until the end of the document and get no such event.
* A handler that defines `OnArrayOfTables(place, id)` (it is not in
  `BaseHandler`) gets arrays of tables there instead of in `OnArray()`.

### Ids and places

TOML lets a document reopen a table long after it was first defined
(`[a.b]` … `[c]` … `[a.d]`), so events cannot be nested the way YAML events
are. Instead, every table and array gets an `Id`: the root table is
`kRootId` (0), and each new container takes the next id. Every event carries
a `Place`:

| Field | Meaning |
| --- | --- |
| `parent` | id of the table or array the value belongs to |
| `key` | its key, when the parent is a table |
| `index` | its index, when the parent is an array |
| `in_array` | which of the two applies |

The guarantees are:

* Events come in document order.
* A container is reported before anything inside it, and ids are
  consecutive. A binding can therefore keep a vector indexed by id.
* Array indices are consecutive.
* No key is reported twice in a table.

All table rules (duplicate keys, redefined tables, dotted keys that extend
inline or explicitly defined tables, `[[x]]` on a static array) are checked
by the parser, through an index of the document's keys. Each table keeps a
short list of its children, and a table with more than eight moves them to
a hash table. The keys of a closed inline table are never hashed, since
nothing can look them up again. When the next `[[x]]` element starts, the
index entries of the previous element are reused, so a long array of tables
needs only as much index as its largest element.

### Lifetimes

String views passed to the handler are valid only during the call. Strings
and keys are slices of the input when they contain no escapes and no CRLF
line ends. Otherwise they point into a scratch buffer.

### Input

`Parse()` takes UTF-8, with or without a byte order mark. One pass before
parsing validates the encoding (16 bytes at a time, or with simdutf). It also
rejects control characters and bare CRs, so the parser itself never checks
for them. Inputs of 4 GiB or more fail with `Error::kInputTooLarge`.

The input must not change while `Parse()` runs, since the parser relies on
that one pass. A binding that parses memory other code can write to (such as
a `SharedArrayBuffer`) should copy it first.

Scanning uses 16-byte vectors: GCC and Clang vector extensions, which
compile to SSE2, NEON and so on, or SSE2 intrinsics on x64 MSVC. Define
`POMODORO_NO_SIMD` for portable 8-byte loops only.

### Datetimes

`Datetime` holds the parsed fields: `kind` (offset date-time, local
date-time, local date, local time), the date and time, `nanosecond`, and
`offset_minutes`. `FormatDatetime()` writes it back in RFC 3339 form.

### Options

`ParseOptions::max_depth` (default 256) limits nesting of inline arrays and
tables. Dotted keys inside inline tables count toward it.

Table headers and dotted keys outside inline tables are not limited: each
key part nests one more table, so `[a.a.a...]` or `a.a.a... = 1` in a
200 KiB input is 100,000 tables deep. The parser does not recurse on them,
but code that walks the result recursively (building a tree, converting it,
comparing or freeing it) can overflow its stack. Such code should limit the
depth itself. A handler can do so as it goes: a container's depth is its
`parent`'s plus one, kept in a vector indexed by id, and returning `false`
stops the parse.

## Emitting

```cpp
#include <pomodoro/emitter.hpp>

std::string out;
pomodoro::Emitter<> emitter(&out);
emitter.Key("name");
emitter.String("pomodoro");
emitter.Key("server");
emitter.BeginTable();         // [server]
emitter.Key("ports");
emitter.BeginArray();
emitter.Integer(8000);
emitter.Integer(8001);
emitter.EndArray();
emitter.EndTable();
pomodoro::EmitResult result = emitter.Finish();
```

* Plain values must come before sub-tables in each table, because TOML has
  no way to return to a table after one of its sub-tables. Calls that break
  this rule fail with `kInvalidState`.
* A table's header is written lazily, so a table that holds only sub-tables
  gets no header.
* Arrays of tables use `[[ ]]`, and tables inside arrays or inline tables
  are written inline.
* Keys are bare when they can be. Strings are literal (`'...'`) when that
  avoids escapes, and basic otherwise.
* Floats use the shortest form that round-trips, always contain `.` or `e`,
  and include `inf` and `nan`. Values with few decimals (such as `0.25` or
  `1234.5`) take a fast path that gives the same output as
  `std::to_chars`.
* Output uses only TOML 1.0 syntax (`\u` escapes, not `\x` or `\e`), so
  1.0 parsers read it too.
* `EmitOptions::escape_non_ascii` escapes non-ASCII characters.
  `ascii_only()` reports whether the output is pure ASCII, so a binding can
  create a one-byte string without scanning it again.
* `Emitter<>` writes directly into a `std::string`. Any other sink can be
  passed as the template parameter, and output is buffered in 64 KiB chunks.
  A sink must not call the emitter that is writing to it.
* `Reset()` reuses an emitter.

## Building and testing

```sh
cmake -B build -G Ninja && ninja -C build
test/fetch-suite.sh                     # pinned toml-test checkout
build/pomodoro_unit && build/pomodoro_emit
python3 test/check_suite.py build/pomodoro_json test/toml-test
```

`pomodoro_unit` covers events, the table rules, errors and their positions,
and limits. `pomodoro_emit` round-trips every valid suite case through the
emitter (plain and ASCII-only, checking that a second round trip changes
nothing), 200,000 random floats, and a million values checked against
`std::to_chars` for the float fast path. `test/diff_tomllib.py` compares
the table rules with Python's `tomllib` on random documents built so that
keys collide and tables are redefined. There are two libFuzzer targets,
`fuzz.cc` for the parser and `fuzz_emit.cc` for the emitter, which checks
that output parses back as the same values. `pomodoro.gyp` builds the
library for Node.js.

## Benchmarks

`pomodoro_bench` measures generated 8 MiB corpora:

* **lockfile**: many `[[package]]` tables, like `Cargo.lock` or `uv.lock`;
* **config**: many sections with mixed values;
* **data**: arrays and inline tables of numbers and datetimes;
* **text**: long basic, literal and multi-line strings.

There are two parser handlers and one emitter measurement:

* **events** parses only, with a handler that reads every value;
* **tree** also builds a heap-allocated tree (`test/tree.h`), a stand-in for
  the work a binding does;
* **emit** writes that tree with `Key()`, `String()`, `Integer()` and so on,
  the way a binding serializes values (MiB/s of output).

Clang 22, CMake Release build, x86-64 (Intel Xeon w9-3575X), no optional
dependencies, MiB/s, best of 10 (run-to-run variation is about 5-10%):

| Input | events | tree | emit |
| --- | ---: | ---: | ---: |
| lockfile | 1,030 | 296 | 939 |
| config | 361 | 154 | 629 |
| data | 326 | 140 | 317 |
| text | 1,711 | 723 | 1,946 |

Small documents, in nanoseconds per call:

| Input | Bytes | events | tree | emit |
| --- | ---: | ---: | ---: | ---: |
| `pyproject.toml` | 1,100 | 1,527 | 4,874 | 1,333 |
| `Cargo.toml` | 383 | 699 | 2,132 | 621 |

Building values costs more than parsing, so in an embedding such as a
JavaScript binding, creating objects is likely to dominate. Config and data
parse more slowly than lockfile and text because they have more, shorter
values. Every key is checked against the document's key index, and every
number is converted. `pomodoro_bench --write-corpora DIR` writes the corpora
as files, for measuring other libraries.

### Compared with other libraries

For context, three other libraries were measured on the same machine and
corpora:

* [toml++](https://github.com/marzer/tomlplusplus) 3.5.1, the C++ library
  vendored by the TOML support proposed for Node.js;
* [toml11](https://github.com/ToruNiina/toml11) 4.4.0, a widely used C++
  library;
* [tomlc17](https://github.com/cktan/tomlc17) (commit `93f6a3e`), the C
  successor to tomlc99.

All were built with Clang 22 at `-O3`, each into its own program sharing one
harness. Each parse builds the library's document and frees it, and so does
pomodoro's `tree` column. bench.cc reuses its tree between runs, so these
pomodoro `tree` numbers are lower than the ones above.

For every corpus, the output of each library's emitter was parsed back by
pomodoro and checked to give the same values as the input. tomlc17 was run
with UTF-8 validation on (`check_utf8`), because pomodoro always validates.

**Parsing**, MiB/s, best of 10 (toml11 best of 3):

| Input | toml11 | toml++ | pomodoro, tree | pomodoro, events |
| --- | ---: | ---: | ---: | ---: |
| lockfile | 2 | 122 | 148 | 1,108 |
| config | 3 | 58 | 95 | 391 |
| data | 1 | 52 | 64 | 350 |
| text | 7 | 288 | 659 | 1,735 |

tomlc17 limits tables and arrays to 16,384 entries (`TABLE_MAX`,
`ARRAY_MAX`), and all four corpora exceed that, so it is measured only on
small documents. The limit is deliberate: it finds keys by linear search and
grows each table one entry at a time, which would be quadratic without it.

**Emitting**, MiB/s of output. Each library writes the document it parsed
into a `std::string`. toml++ writes to a `std::ostringstream`, whose string
is then moved out. tomlc17 has no emitter.

| Input | toml11 | toml++ | pomodoro |
| --- | ---: | ---: | ---: |
| lockfile | 44 | 217 | 929 |
| config | 17 | 153 | 607 |
| data | 18 | 77 | 355 |
| text | 85 | 285 | 1,972 |

**Small documents**, nanoseconds per call:

| Input | toml11 | toml++ | tomlc17 | pomodoro, tree | pomodoro, events |
| --- | ---: | ---: | ---: | ---: | ---: |
| `pyproject.toml`, parse | 361,157 | 8,538 | 7,115 | 4,882 | 1,423 |
| `Cargo.toml`, parse | 129,391 | 3,866 | 2,843 | 2,169 | 645 |
| `pyproject.toml`, emit | 40,848 | 5,065 | | 1,345 | |
| `Cargo.toml`, emit | 17,987 | 1,869 | | 674 | |

How to read these numbers:

* **The libraries do different amounts of work.** toml++, toml11 and tomlc17
  each build a document tree that the caller then reads. pomodoro hands each
  value to a handler, and the `events` column builds nothing. Compare the
  `tree` column with the others to see the cost of building a tree.
* **pomodoro's tree is a simple stand-in.** Every value in it holds a
  `std::string`, a `Datetime` and two `std::vector`s, and its table holds
  a `std::string` copy of its key. That makes it only a little faster than
  toml++'s tree on lockfile and data. A binding builds its own values
  instead: in Node.js, pomodoro parsed these corpora 3.3-3.9 times faster
  than toml++.
* **toml11 keeps more.** By default it keeps every value's comments, source
  location and formatting (integer base, string style, table layout), and
  its output reproduces the input's layout. That is a feature for editing
  tools, and it explains much of the difference. Its cost is linear, about
  3 MiB/s whatever the document's size.
* **Specification versions differ.** pomodoro and tomlc17 implement TOML
  1.1. toml++ implements 1.0 with some 1.1 features behind a flag. toml11
  implements 1.0 by default and 1.1 when asked (`toml::spec::v(1,1,0)`).
  All were run with their defaults.
* **Scope differs.** toml++ and toml11 provide full document APIs: node
  lookup and paths, editing, type conversion, and (toml++) JSON and YAML
  output. tomlc17 provides lookup and merging. pomodoro provides events and
  an emitter, and leaves the document to the caller.
* **toml++, toml11 and tomlc17 are mature.** All three have been in wide use
  for years. pomodoro is new.
* **The corpora are synthetic** and come from pomodoro's own benchmark. Real
  documents vary, and so will the ratios. The numbers come from a single
  x86-64 machine.

### Memory use

Heap use was measured for the same libraries and corpora by replacing
`malloc`, `free` and related functions with versions that count live bytes,
the peak and the number of allocations (`operator new` in libstdc++ calls
`malloc`). Measurements start after the input is loaded, so they show what
each library needs beyond holding the input. *Peak* is the most memory in
use at any point. *Held* is what the parsed document still holds when
parsing returns.

**Parsing.** pomodoro does not allocate per value: parsing made 4 to 134
allocations for the corpora, and 5 or 6 for the small documents. Its memory
is the key index, which has one entry per key so that duplicate keys and
redefined tables can be detected. Entries are stored in blocks of 4,096
(the first starts at 64 and doubles), and large tables add a hash table that
grows by doubling, so the peak was 0.5 to 2.3 times the input. The
lockfile's peak was 3 KiB, because the entries of each `[[package]]`
element are reused for the next one. Strings and keys are slices of the
input when they have no escapes, so the index holds no copies of them. A binding that
builds values from the events keeps nothing of pomodoro's after `Parse()`
returns. For a JavaScript binding, the values live on the JavaScript heap.

Memory as a multiple of input size (peak / held), and allocations:

| Input | toml11 | toml++ | pomodoro, tree | pomodoro, events |
| --- | ---: | ---: | ---: | ---: |
| lockfile | 25.0x / 13.4x, 104M | 5.9x / 5.9x, 609k | 13.8x / 10.0x, 322k | 3 KiB / 0, 4 |
| config | 22.9x / 21.9x, 131M | 10.3x / 10.2x, 1.0M | 14.8x / 11.0x, 407k | 2.3x / 0, 134 |
| data | 39.8x / 38.8x, 230M | 11.8x / 11.8x, 1.28M | 27.3x / 19.1x, 441k | 2.1x / 0, 134 |
| text | 6.6x / 5.6x, 47M | 2.9x / 2.9x, 242k | 4.4x / 3.4x, 121k | 0.5x / 0, 49 |

The `tree` column is mostly the test tree, which holds more per value than
toml++'s nodes do. Its peak exceeds what it holds because the key index and
the tree's growing vectors are alive at the same time.

On the small documents, the peaks were:

* `pyproject.toml`: 3 KiB for pomodoro events, 10 KiB for toml++, 12 KiB for
  tomlc17, 16 KiB for pomodoro's tree and 25 KiB for toml11;
* `Cargo.toml`: 3 KiB, 5 KiB, 8 KiB, 10 KiB and 11 KiB respectively.

**Emitting.** With the output discarded, pomodoro's emitter needed at most
180 KiB and 17 allocations for these corpora (3 KiB for `pyproject.toml`),
and this does not grow with the length of the document. That memory is the
output buffer, the current header path and the stack of open tables. The
buffer is passed to the sink once it holds 64 KiB, so its capacity grows to
128 KiB, or more for a single longer value. A `std::string` is written
directly, without that buffer, so the string is all the memory. It grows by
doubling, so the old and new buffers briefly coexist, and the peak was 2.0
to 2.9 times the output for pomodoro, 1.5 to 2.9 times for toml++ and 2.0
to 3.0 times for toml11 (where in that range a document falls depends on
how its length meets the doubling). Reserving the string avoids this, as
does a sink that writes the output elsewhere in chunks (for example a
binding that creates the JavaScript string from them).

## License

MIT. See [LICENSE](LICENSE).
