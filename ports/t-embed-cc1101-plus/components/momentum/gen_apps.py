#!/usr/bin/env python3
"""Application tables and source lists from the application manifests

The counterpart of scripts/fbt_tools/fbt_apps.py for the ESP-IDF build. It shares the
manifest code with fbt, but not the generator, because that depends on SCons.

Differences to a Flipper build:
 * SETTINGS and MENUEXTERNAL applications are not FAPs on the SD card but linked into the
   firmware. The menus still list them as external, and the loader finds the internal
   application when it looks for the name.
 * EXTERNAL applications and PLUGINs that are asked for by name are linked in as well, each
   one with all its symbols hidden but the entry point: they contain copies of each other's
   sources. The loader finds them by the name of their file, see linked_apps.h.
 * Manifests in the port directory replace applications of the same appid.
"""

import argparse
import os
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "scripts"))

from fbt.appmanifest import (  # noqa: E402
    AppBuildset,
    AppManager,
    FlipperApplication,
    FlipperAppType,
)

# The manifests only know the Flipper targets. Everything restricted to f7 needs hardware
# that this board has as well, or is replaced by the port.
MANIFEST_TARGET = "f7"

# Replaced by files of the port
REPLACED_SOURCES = (
    "applications/services/cli/cli_command_gpio.c",
    "applications/services/loader/firmware_api/firmware_api.cpp",
    "applications/services/rpc/rpc_gpio.c",
    "applications/debug/unit_tests/unit_test_api_table.cpp",
)

# Copies of firmware functions for applications built as a FAP, duplicates when linked in
SKIPPED_DIRECTORY = "mock_imports"

BUILTIN_TYPES = (
    FlipperAppType.SERVICE,
    FlipperAppType.SYSTEM,
    FlipperAppType.APP,
    FlipperAppType.ARCHIVE,
    FlipperAppType.SETTINGS,
    FlipperAppType.MENUEXTERNAL,
    FlipperAppType.STARTUP,
)

APPLICATION_DIRECTORIES = ("services", "main", "settings", "system", "debug")

ISOLATED_TYPES = (FlipperAppType.EXTERNAL, FlipperAppType.PLUGIN)


# Where doubling the stack, as for all threads, is not enough. Bluetooth: calls NimBLE itself.
STACK_SIZES = {"bt": 1536}


def find_manifests(directories):
    for directory in directories:
        yield from sorted(directory.glob(FlipperApplication.APP_MANIFEST_DEFAULT_NAME))
        yield from sorted(
            directory.glob("*/" + FlipperApplication.APP_MANIFEST_DEFAULT_NAME)
        )


def load_apps(port_dir, directories):
    manifests = list(find_manifests([port_dir]))
    replacements = AppManager()
    for manifest in manifests:
        replacements.load_manifest(str(manifest), manifest.parent)

    manager = AppManager()
    manager.known_apps.update(replacements.known_apps)
    for app in replacements.known_apps.values():
        app._appmanager = manager

    for manifest in find_manifests(directories):
        manifests.append(manifest)
        # Loaded on its own first: an application of the port wins over the original
        loaded = AppManager()
        loaded.load_manifest(str(manifest), manifest.parent)
        for app in loaded.known_apps.values():
            if app.appid in replacements.known_apps:
                continue
            app._appmanager = manager
            manager._add_known_app(app)
    return manager, manifests


def plugins_of(manager, parent):
    return [
        app.appid
        for app in manager.known_apps.values()
        if app.apptype == FlipperAppType.PLUGIN and parent in app.requires
    ]


def gather_sources(app):
    directory = pathlib.Path(app._apppath)
    include = [s for s in app.sources if not s.startswith("!")]
    exclude = [s[1:] for s in app.sources if s.startswith("!")]

    paths = set()
    for pattern in include:
        # Like in fbt, a pattern without a folder is searched for in all of them
        paths.update(
            directory.glob(pattern) if "/" in pattern else directory.rglob(pattern)
        )
    for path in sorted(paths):
        relative = path.relative_to(directory)
        if path.suffix not in (".c", ".cpp") or not path.is_file():
            continue
        if SKIPPED_DIRECTORY in relative.parts:
            continue
        # The name of a folder excludes everything in it
        parts = [relative, *relative.parents][:-1]
        if any(part.match(pattern) for part in parts for pattern in exclude):
            continue
        yield path


def icon(app):
    return f"&{app.icon}" if app.icon else "NULL"


def defines(app):
    # Either a name or a pair with the value
    return ["=".join(d) if isinstance(d, tuple) else d for d in app.cdefines]


def isolated_entry(app):
    # Not all of them have a unique name for it
    return f"linked_{app.appid}"


def internal_entry(app):
    entry = app.entry_point if app.apptype in BUILTIN_TYPES else isolated_entry(app)
    flags = "|".join(f"FlipperApplicationFlag{flag}" for flag in app.flags)
    return (
        f"    {{.app = {entry},\n"
        f'     .name = "{app.name}",\n'
        f'     .appid = "{app.appid}",\n'
        f"     .stack_size = {STACK_SIZES.get(app.appid, app.stack_size)},\n"
        f"     .icon = {icon(app)},\n"
        f"     .flags = {flags}}},"
    )


def external_entry(app):
    # The path is what the loader is asked to start
    return f'    {{.name = "{app.name}", .icon = {icon(app)}, .path = "{app.name}"}},'


def generate_tables(buildset, isolated):
    def of(*types):
        return [app for t in types for app in buildset.get_apps_of_type(t)]

    lines = [
        "/* Generated by gen_apps.py */",
        '#include "applications.h"',
        '#include "linked_apps.h"',
        "#include <assets_icons.h>",
        "",
        'const char* FLIPPER_AUTORUN_APP_NAME = "";',
        "",
    ]
    for app in of(*BUILTIN_TYPES):
        if app.apptype == FlipperAppType.STARTUP:
            lines.append(f"extern void {app.entry_point}(void);")
        else:
            lines.append(f"extern int32_t {app.entry_point}(void* p);")
    tools = [app for app in isolated if app.apptype == FlipperAppType.EXTERNAL]
    plugins = [app for app in isolated if app.apptype == FlipperAppType.PLUGIN]
    for app in tools:
        lines.append(f"extern int32_t {isolated_entry(app)}(void* p);")
    for app in plugins:
        lines.append(
            f"extern const FlipperAppPluginDescriptor* {isolated_entry(app)}(void);"
        )

    def table(c_type, name, entries):
        lines.append(f"\nconst {c_type} {name}[] = {{")
        lines.extend(entries)
        lines.append("};")
        lines.append(f"const size_t {name}_COUNT = COUNT_OF({name});")

    linked_externals = (FlipperAppType.SETTINGS, FlipperAppType.MENUEXTERNAL)
    for name, types in (
        ("FLIPPER_SERVICES", (FlipperAppType.SERVICE,)),
        ("FLIPPER_SYSTEM_APPS", (FlipperAppType.SYSTEM, *linked_externals)),
        ("FLIPPER_APPS", (FlipperAppType.APP,)),
        ("FLIPPER_DEBUG_APPS", ()),
    ):
        apps = of(*types) + (tools if name == "FLIPPER_SYSTEM_APPS" else [])
        table("FlipperInternalApplication", name, map(internal_entry, apps))
    table(
        "LinkedPlugin",
        "LINKED_PLUGINS",
        (
            f'    {{.appid = "{app.appid}", .entry_point = {isolated_entry(app)}}},'
            for app in plugins
        ),
    )
    table(
        "FlipperInternalOnStartHook",
        "FLIPPER_ON_SYSTEM_START",
        (f"    {app.entry_point}," for app in of(FlipperAppType.STARTUP)),
    )
    for name, app_type in (
        ("FLIPPER_SETTINGS_APPS", FlipperAppType.SETTINGS),
        ("FLIPPER_EXTERNAL_APPS", FlipperAppType.MENUEXTERNAL),
    ):
        table("FlipperExternalApplication", name, map(external_entry, of(app_type)))

    (archive,) = of(FlipperAppType.ARCHIVE)
    entry = internal_entry(archive).strip().rstrip(",")
    lines.append(f"\nconst FlipperInternalApplication FLIPPER_ARCHIVE = {entry};")
    return "\n".join(lines) + "\n"


def write_if_changed(path, content):
    if not path.exists() or path.read_text() != content:
        path.write_text(content)


def write_plugin_markers(plugins, directory):
    """Some applications look for their plugins on the SD card before they load them"""
    for app in plugins:
        if app.fal_embedded or "cli" in app.requires:
            continue
        for parent in app.requires:
            path = directory / "apps_data" / parent / "plugins" / f"{app.appid}.fal"
            path.parent.mkdir(parents=True, exist_ok=True)
            write_if_changed(path, "This plugin is part of the firmware\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--port-apps", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    parser.add_argument("apps", nargs="+", help="appids or <appid>/plugins")
    args = parser.parse_args()

    applications = ROOT / "applications"
    manager, manifests = load_apps(
        args.port_apps.resolve(),
        [applications / name for name in APPLICATION_DIRECTORIES],
    )
    appnames = []
    for name in args.apps:
        parent, _, kind = name.partition("/")
        appnames += plugins_of(manager, parent) if kind == "plugins" else [name]
    buildset = AppBuildset(
        manager,
        hw_target=MANIFEST_TARGET,
        appnames=appnames,
        extra_ext_appnames=[],
        message_writer=lambda message: None,
    )

    apps = [app for app in buildset.apps if app.apptype in BUILTIN_TYPES]
    isolated = [app for app in buildset.apps if app.apptype in ISOLATED_TYPES]
    replaced = {ROOT / source for source in REPLACED_SOURCES}
    sources = sorted({path for app in apps for path in gather_sources(app)} - replaced)

    (args.output / "resources").mkdir(parents=True, exist_ok=True)
    write_plugin_markers(
        [app for app in isolated if app.apptype == FlipperAppType.PLUGIN],
        args.output / "resources",
    )
    write_if_changed(
        args.output / "applications.c", generate_tables(buildset, isolated)
    )

    def cmake_list(name, items):
        return f"set({name}\n" + "".join(f'    "{item}"\n' for item in items) + ")\n"

    write_if_changed(
        args.output / "apps.cmake",
        "# Generated by gen_apps.py\n"
        + cmake_list("MOMENTUM_APP_SRCS", map(os.fspath, sources))
        + cmake_list(
            "MOMENTUM_APP_DEFINES", sorted({d for app in apps for d in defines(app)})
        )
        + cmake_list("MOMENTUM_APP_MANIFESTS", map(os.fspath, manifests))
        + cmake_list("MOMENTUM_ISOLATED", (app.appid for app in isolated))
        + "".join(
            f"set({app.appid}_ENTRY {app.entry_point})\n"
            f"set({app.appid}_SYMBOL {isolated_entry(app)})\n"
            f'set({app.appid}_DIR "{app._apppath}")\n'
            + cmake_list(f"{app.appid}_SRCS", map(os.fspath, gather_sources(app)))
            + cmake_list(f"{app.appid}_DEFINES", defines(app))
            for app in isolated
        ),
    )


if __name__ == "__main__":
    main()
