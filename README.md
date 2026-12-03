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
* **Fast.** Parses at roughly 160-910 MiB/s on typical inputs, 3-4 times
  faster than toml++, with 34-38 heap allocations per document whatever its
  size (see [Benchmarks](#benchmarks)).
* **Emitter included.** A streaming emitter writes TOML from calls such as
  `BeginTable()` and `String()`. Whatever a valid call sequence produces reads
  back as the same values.
* **Small.** About 2,200 lines for both headers, against about 19,400 for
  toml++ and 18,400 for toml11.
* **Embeddable.** No exceptions, no RTTI, no global state, and no copy of the
  input. Optional use of [simdutf](https://github.com/simdutf/simdutf) and
  [fast_float](https://github.com/fastfloat/fast_float).

## Usage

```cpp
#include <pomodoro/pomodoro.hpp>

struct Handler : pomodoro::BaseHandler {
  bool OnTable(const pomodoro::Place& place, pomodoro::Id id);
  bool OnArray(const pomodoro::Place& place, pomodoro::Id id);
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
by the parser, through one hash index of keys for the whole document.

### Lifetimes

String views passed to the handler are valid only during the call. Strings
and keys are slices of the input when they contain no escapes and no CRLF
line ends. Otherwise they point into a scratch buffer.

### Input

`Parse()` takes UTF-8, with or without a byte order mark. One pass before
parsing validates the encoding (word at a time, or with simdutf). It also
rejects control characters and bare CRs, so the parser itself never checks
for them.

### Datetimes

`Datetime` holds the parsed fields: `kind` (offset date-time, local
date-time, local date, local time), the date and time, `nanosecond`, and
`offset_minutes`. `FormatDatetime()` writes it back in RFC 3339 form.

### Options

`ParseOptions::max_depth` (default 256) limits nesting of inline arrays and
tables. Dotted keys inside inline tables count toward it.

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
  and include `inf` and `nan`.
* Output uses only TOML 1.0 syntax (`\u` escapes, not `\x` or `\e`), so
  1.0 parsers read it too.
* `EmitOptions::escape_non_ascii` escapes non-ASCII characters.
  `ascii_only()` reports whether the output is pure ASCII, so a binding can
  create a one-byte string without scanning it again.
* `Emitter<>` writes to a `std::string`. Any other sink can be passed as the
  template parameter, and output is buffered in 64 KiB chunks.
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
nothing) plus 200,000 random floats. There are two libFuzzer targets,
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
| lockfile | 454 | 191 | 860 |
| config | 188 | 100 | 514 |
| data | 164 | 91 | 259 |
| text | 913 | 460 | 813 |

Small documents, in nanoseconds per call:

| Input | Bytes | events | tree | emit |
| --- | ---: | ---: | ---: | ---: |
| `pyproject.toml` | 1,100 | 1,859 | 5,342 | 1,607 |
| `Cargo.toml` | 383 | 837 | 2,301 | 729 |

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
pomodoro numbers are a little lower than the ones above.

For every corpus, the output of each library's emitter was parsed back by
pomodoro and checked to give the same values as the input. tomlc17 was run
with UTF-8 validation on (`check_utf8`), because pomodoro always validates.

**Parsing**, MiB/s, best of 10 (toml11 best of 3):

| Input | toml11 | toml++ | pomodoro, tree | pomodoro, events |
| --- | ---: | ---: | ---: | ---: |
| lockfile | 2 | 116 | 113 | 399 |
| config | 2 | 51 | 70 | 220 |
| data | 1 | 50 | 49 | 183 |
| text | 7 | 264 | 458 | 902 |

tomlc17 limits tables and arrays to 16,384 entries (`TABLE_MAX`,
`ARRAY_MAX`), and all four corpora exceed that, so it is measured only on
small documents. The limit is deliberate: it finds keys by linear search and
grows each table one entry at a time, which would be quadratic without it.

**Emitting**, MiB/s of output. Each library writes the document it parsed
into a `std::string`. toml++ writes to a `std::ostringstream`, whose string
is then moved out. tomlc17 has no emitter.

| Input | toml11 | toml++ | pomodoro |
| --- | ---: | ---: | ---: |
| lockfile | 41 | 206 | 772 |
| config | 16 | 136 | 427 |
| data | 17 | 67 | 272 |
| text | 72 | 277 | 786 |

**Small documents**, nanoseconds per call:

| Input | toml11 | toml++ | tomlc17 | pomodoro, tree | pomodoro, events |
| --- | ---: | ---: | ---: | ---: | ---: |
| `pyproject.toml`, parse | 380,929 | 8,699 | 7,528 | 5,437 | 1,767 |
| `Cargo.toml`, parse | 134,932 | 4,154 | 3,034 | 2,315 | 754 |
| `pyproject.toml`, emit | 42,862 | 5,422 | | 1,766 | |
| `Cargo.toml`, emit | 18,716 | 2,043 | | 808 | |

How to read these numbers:

* **The libraries do different amounts of work.** toml++, toml11 and tomlc17
  each build a document tree that the caller then reads. pomodoro hands each
  value to a handler, and the `events` column builds nothing. Compare the
  `tree` column with the others to see the cost of building a tree.
* **pomodoro's tree is a simple stand-in.** Every value in it holds a
  `std::string`, a `Datetime` and two `std::vector`s, and its table holds
  a `std::string` copy of its key. That makes it about as fast as toml++'s tree on
  lockfile and data. A binding builds its own values instead: in Node.js,
  pomodoro parsed these corpora 2.2-2.9 times faster than toml++.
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

**Parsing.** pomodoro does not allocate per value: parsing made 34 to 38
allocations for any corpus, and 9 to 12 for the small documents. Its memory
is the key index, which has one entry per key so that duplicate keys and
redefined tables can be detected. The index grows by doubling, so its peak
was 1 to 4 times the input. Strings and keys are slices of the input when
they have no escapes, so the index holds no copies of them. A binding that
builds values from the events keeps nothing of pomodoro's after `Parse()`
returns. For a JavaScript binding, the values live on the JavaScript heap.

Memory as a multiple of input size (peak / held), and allocations:

| Input | toml11 | toml++ | pomodoro, tree | pomodoro, events |
| --- | ---: | ---: | ---: | ---: |
| lockfile | 25.0x / 13.4x, 104M | 5.9x / 5.9x, 609k | 15.1x / 10.0x, 322k | 2.0x / 0, 34 |
| config | 22.9x / 21.9x, 131M | 10.3x / 10.2x, 1.0M | 15.2x / 11.0x, 407k | 4.0x / 0, 38 |
| data | 39.8x / 38.8x, 230M | 11.8x / 11.8x, 1.28M | 28.7x / 19.1x, 441k | 4.0x / 0, 36 |
| text | 6.6x / 5.6x, 47M | 2.9x / 2.9x, 242k | 4.7x / 3.4x, 121k | 1.0x / 0, 35 |

The `tree` column is mostly the test tree, which holds more per value than
toml++'s nodes do. Its peak exceeds what it holds because the key index and
the tree's growing vectors are alive at the same time.

On the small documents, the peaks were:

* `pyproject.toml`: 4 KiB for pomodoro events, 10 KiB for toml++, 12 KiB for
  tomlc17, 15 KiB for pomodoro's tree and 25 KiB for toml11;
* `Cargo.toml`: 2 KiB, 5 KiB, 8 KiB, 8 KiB and 11 KiB respectively.

**Emitting.** With the output discarded, pomodoro's emitter needed at most
180 KiB and 17 allocations for these corpora (3 KiB for `pyproject.toml`),
and this does not grow with the length of the document. That memory is the
output buffer, the current header path and the stack of open tables. The
buffer is passed to the sink once it holds 64 KiB, so its capacity grows to
128 KiB, or more for a single longer value. When the output is a `std::string`, the string dominates.
The string grows by doubling, so the old and new buffers briefly coexist,
and the peak was 1.5 to 2.8 times the output for pomodoro, 1.5 to 2.9 times
for toml++ and 2.0 to 3.0 times for toml11. Reserving the string avoids
this, as does a sink that writes the output elsewhere in chunks (for example
a binding that creates the JavaScript string from them).

## License

MIT. See [LICENSE](LICENSE).
