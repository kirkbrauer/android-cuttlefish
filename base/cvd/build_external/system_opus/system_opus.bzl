"""The system's opus, as the repository @system_opus.

libwebrtc's vendored third_party/opus/src/include/opus.h is a shim that does `#include <opus/opus.h>` and
expects a system opus. On Linux /usr/include is on the default search path, so that works; on macOS opus comes
from Homebrew, whose prefix is not on that path, and an `-isystem /opt/homebrew/include` is rejected by the
sandbox ("references a path outside of the execution root"). The repository links Homebrew's opus into the
build instead.

Only macOS uses it (the deps that name it are a `select` on `@platforms//os:macos`): elsewhere the repository is
an empty library, and needs nothing installed.
"""

_BUILD = """\
cc_library(
    name = "opus",
    hdrs = glob(["include/opus/*.h"]),
    includes = ["include"],
    srcs = {srcs},
    visibility = ["//visibility:public"],
)
"""

def _opus_prefix(repository_ctx):
    """Homebrew's opus: `$OPUS_PREFIX`, else `$HOMEBREW_PREFIX/opt/opus`, else the default prefixes."""
    candidates = []
    if repository_ctx.getenv("OPUS_PREFIX"):
        candidates.append(repository_ctx.getenv("OPUS_PREFIX"))
    if repository_ctx.getenv("HOMEBREW_PREFIX"):
        candidates.append(repository_ctx.getenv("HOMEBREW_PREFIX") + "/opt/opus")
    candidates += ["/opt/homebrew/opt/opus", "/usr/local/opt/opus"]
    for prefix in candidates:
        if repository_ctx.path(prefix + "/include/opus/opus.h").exists and \
           repository_ctx.path(prefix + "/lib/libopus.a").exists:
            return prefix
    fail("opus is needed on macOS: brew install opus (or set OPUS_PREFIX to a prefix with " +
         "include/opus/opus.h and lib/libopus.a); looked in " + ", ".join(candidates))

def _system_opus_impl(repository_ctx):
    if "mac" not in repository_ctx.os.name.lower():
        repository_ctx.file("BUILD.bazel", _BUILD.format(srcs = "[]"))
        return
    prefix = _opus_prefix(repository_ctx)
    repository_ctx.symlink(prefix + "/include", "include")
    repository_ctx.symlink(prefix + "/lib/libopus.a", "lib/libopus.a")
    repository_ctx.file("BUILD.bazel", _BUILD.format(srcs = '["lib/libopus.a"]'))

system_opus_repository = repository_rule(
    implementation = _system_opus_impl,
    environ = ["OPUS_PREFIX", "HOMEBREW_PREFIX"],
    local = True,
)

def _system_opus_extension_impl(_module_ctx):
    system_opus_repository(name = "system_opus")

system_opus = module_extension(implementation = _system_opus_extension_impl)
