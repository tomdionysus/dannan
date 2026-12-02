# config::Reader gives the caller yaml-cpp's native node (0.13.0)

The maintainer, 2026-12-01, answering Manannan's ask (plugin blocks under `source.<name>` and
`registry.<name>`: maps and lists of maps a program hands to its plugins whole, which the reader
reports as misspelt keys at every start): "It should be really reworked to give the caller the
yamlcpp native." Macha will read its own sections through it in the release after 0.97.0, so
operators migrate once. Both want the shape before it lands.

## What the reader does now

`Reader` walks the file and `secrets.yaml` against declared flat settings (value, list, toggle),
keeps each as strings with the layer that gave it, and lets the environment and the command line
override. A key no setting reads is a warning. A program cannot declare or read anything
structured, and parses its own file a second time if it needs to.

## The shape proposed

1. `Settings::document()`: the file with `secrets.yaml` merged over it, as a `YAML::Node`. Maps
   merge key by key, the secrets winning; a scalar or a sequence in the secrets replaces the
   file's. An empty map when no file was read.
2. `Settings::node(const std::string& key)`: the node at a dotted key in that document, null when
   absent: `settings.node("source.route53")` is the plugin's block, whole.
3. `Setting::Kind::node`: declares a key whose subtree the program reads itself. The reader does
   not walk under it, warns about nothing there, and makes no flag or variable for it (a
   structured value has no flag or variable form). Every other key not declared is still a
   warning.
4. The flat settings are unchanged: the five layers, the naming rule, the typed reads and the
   refusals in one form. A value a flag or variable overrides is read through them, as now; the
   document is the file's view, for what only a file can hold.
5. yaml-cpp in the interface: `dannan/config/config.h` includes `<yaml-cpp/yaml.h>`;
   `dannan::dannan` links yaml-cpp publicly and the CMake package config finds it;
   `libdannan-dev` depends on `libyaml-cpp-dev`.
6. `run_node_program` passes the same `Settings`, so a program's root reads its blocks from it.
   SIGHUP rereads nothing here, as now.

## The alternative

A fuller rework, the document as the reader's core: every setting read as a node (`node.as<T>()`)
and the environment and flags written into the document before it is read. One model, but every
consumer's typed reads change, and a flag or variable has no structured form, so the layering
rules would be restated over nodes.

## Tests

The merge (map, scalar, sequence, secrets over file), node() at depth and absent, a node setting
silencing exactly its subtree and no sibling, a node setting given a flag refused at declaration,
the flat layering unchanged, and one example (examples/settings.cpp) reading a plugin block.
