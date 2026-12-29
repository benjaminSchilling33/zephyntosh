# Contributing to Zephyntosh

Zephyntosh is a hobby project. This file says where things live, what to run
before a change, and how commits and documentation pages are written. The
documentation is at <https://benjaminschilling33.github.io/zephyntosh/>.
Coding agents start with [AGENTS.md](AGENTS.md), which is the short form of
this file.

The project was written almost entirely by AI coding agents, directed and
reviewed by the author. Contributions made with AI are welcome on the same
terms as any other: you have read the change, you have run the tests that
cover it, and the text says where each result was measured.

## Where things live

The repository is a west manifest and one Zephyr module. What goes into
`app/`, `drivers/`, `subsys/` and `lib/` is described in
[Repository layout](docs/layout.md); the module itself in
[Module and drivers](docs/module.md).

## Before a change

1. Set up the workspace and the environment:
   [Development environment](docs/development.md).
2. Build the image for both boards (`mac_classic` and `mac_se`):
   [Building](docs/development.md#building).
3. Run the unit and driver tests with twister, and the Snow end-to-end test
   of the part you changed: [Testing](docs/testing.md).
4. For a change in `docs/` or a `README.md`, run the documentation checks:
   [Documentation](docs/testing.md#documentation).

A new full-screen program follows
[Adding a full-screen program](docs/development.md#adding-a-full-screen-program).

## Commits

The subject names the area, then what changed, in lower case and without a
full stop: `area: sub: what changed`. Examples from the history:

```text
mac-classic: games: zblocks: right-aligned numbers were drawn backwards
tests: e2e: snow_ota: no machine-specific default for smpmgr
docs: development: profiling in Snow with tools/snow_irqprof.py
```

Areas in use: `mac-classic` (the module), `drivers`, `app`, `samples`,
`tests`, `tools`, `docs`, `ci`.

## Licence

Contributions are licensed under Apache-2.0, like the rest of the repository
([LICENSE](LICENSE)). Every source file starts with an SPDX header, as the
existing files do:

```c
/* SPDX-License-Identifier: Apache-2.0 */
```

Do not copy code from GPL sources. Third-party material is listed in
[NOTICE](NOTICE).

## Documentation style

The rules follow the Zephyr
[documentation guidelines](https://docs.zephyrproject.org/latest/contribute/documentation/guidelines.html)
and [Diátaxis](https://diataxis.fr/start-here/), adapted to Markdown.

**Pages**

* File names are lower-case kebab-case. Each page has `title:` and
  `description:` front matter and exactly one H1.
* H1 of a feature or driver page: `name: what it is`. Guides have a plain
  noun phrase ("Network"). Headings are in sentence case, without numbers,
  without trailing punctuation, and no level is skipped.
* A feature or driver page has, in this order and only where it has such
  content: one intro paragraph, a status line, **Use**, **Keys**,
  **Configuration**, page-specific reference sections, **How it works**,
  **Tests**, **Limits**.
* One kind of content per section. **Use** is a how-to: what you need,
  numbered steps, what you should see. Reference sections (keys, options,
  protocols, registers) are tables or lists without instructions or history.
  **How it works** explains and has no step lists.
* One place per fact. Commands are defined in `docs/shell-commands.md`,
  Kconfig options in the **Configuration** section of their page (overview:
  `docs/configuration.md`), terms in `docs/glossary.md`. Other pages link
  there.
* The status line uses the terms of `docs/requirements.md`:
  `<span class="status-hw">real Mac</span>`,
  `<span class="status-emu">emulator</span>`, "not evaluated". Pages describe
  what is true now: no milestone numbers, no diary, no "this page is
  outdated" notes.

**Text**

* British spelling, present tense, no first person; the reader is "you".
  Fixed terms: "the real Mac", "Snow", "the PC".
* Plain ASCII, except where a character is needed (µs, ×, ≥). No dashes or
  arrows as separators in prose and headings.
* Inline code for file names, commands, environment variables, devicetree
  compatibles and Kconfig options (always with the `CONFIG_` prefix).
* Keys use key markup: `++cmd+q++`, `++ctrl+c++`, `++"Return"++`.
* Placeholders are written `<like-this>` and explained below the command.
  The addresses 10.0.0.x are the example setup; say so where they appear.
* `warning` admonitions for things that can break or lose data, `note` and
  `info` for context.

**Code blocks, tables, images, links**

* Every code block names its language: `console` for a session with prompt
  and output (`$ ...`, `mac:~$ ...`), `shell` for commands only, `cfg` for
  Kconfig fragments, `kconfig`, `devicetree`, `cmake`, `c`, `python`,
  `yaml`, `ini`, `powershell`, and `text` for everything else. Never mix
  commands and output in a `shell` block.
* Tables are for tabular data and have a header row and an introducing
  sentence. Long prose belongs in lists or sub-sections.
* Numbered lists are for steps only. List items are parallel in wording.
* Every image has alt text that says what is visible (for a screenshot: the
  essential text on the screen) and a `/// caption` block for context.
* Links between pages are relative. Links to source files use the full
  GitHub URL of the file or directory, never a line number.
* No ROMs, disk images, credentials or local paths.
