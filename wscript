#
# Build rules for Grok Bot watchapp (emery / Pebble Time 2 only).
#
#   pebble build                     release: PKJS talks to the real Grok Bot plugin
#   GROKBOT_DEMO=1 pebble build      emulator build: adds tools/demo/grokbot_demo.js,
#                                    a fake plugin host (the emulator has none)
#   GROKBOT_DEMO=1 GROKBOT_DEMO_SCENE=signedout pebble build
#                                    emulator build whose fake plugin is signed out
#
# Always run "pebble clean" before a release build that follows a demo build.
#
import os

top = '.'
out = 'build'

# Every C warning is an error. -Wno-unused-parameter because Pebble SDK
# callbacks hand us context pointers we often don't need. The SDK demotes a
# few checks back to warnings; re-promote the ones that matter.
STRICT_CFLAGS = ['-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter',
                 '-Wshadow', '-Wformat=2', '-Wpointer-arith',
                 '-Werror=format-truncation', '-Werror=unused-function',
                 '-Werror=unused-variable', '-Werror=unused-value']


def options(ctx):
    ctx.load('pebble_sdk')


def configure(ctx):
    ctx.load('pebble_sdk')
    for platform in ctx.env.TARGET_PLATFORMS:
        env = ctx.all_envs[platform]
        env.append_value('CFLAGS', STRICT_CFLAGS)
        if os.environ.get('GROKBOT_DEMO') == '1':
            env.append_value('CFLAGS', ['-DGROKBOT_DEMO=1'])


def _write_build_flags(ctx):
    """Generate build/js/grokbot_build.js; only rewritten when its content changes."""
    demo = os.environ.get('GROKBOT_DEMO') == '1'
    scene = os.environ.get('GROKBOT_DEMO_SCENE', 'live') if demo else 'live'
    if scene not in ('live', 'signedout'):
        ctx.fatal('GROKBOT_DEMO_SCENE must be live or signedout')
    if demo:
        body = ("// GENERATED (GROKBOT_DEMO=1): EMULATOR DEMO BUILD.\n"
                "module.exports = { demo: true, scene: '%s' };\n" % scene)
    else:
        body = "// GENERATED: release build.\nmodule.exports = { demo: false };\n"
    node = ctx.path.get_bld().make_node('js/grokbot_build.js')
    node.parent.mkdir()
    path = node.abspath()
    old = open(path).read() if os.path.exists(path) else None
    if old != body:
        with open(path, 'w') as f:
            f.write(body)
    return node


def _write_demo(ctx):
    """Generate build/js/grokbot_demo.js: the demo stand-in only for GROKBOT_DEMO=1,
    otherwise an inert stub so the release bundle has no demo code."""
    node = ctx.path.get_bld().make_node('js/grokbot_demo.js')
    node.parent.mkdir()
    if os.environ.get('GROKBOT_DEMO') == '1':
        body = ctx.path.find_node('tools/demo/grokbot_demo.js').read()
    else:
        body = "// GENERATED: release build, no demo code.\nmodule.exports = { install: function () {} };\n"
    path = node.abspath()
    old = open(path).read() if os.path.exists(path) else None
    if old != body:
        with open(path, 'w') as f:
            f.write(body)
    return node


def build(ctx):
    ctx.load('pebble_sdk')

    binaries = []
    cached_env = ctx.env
    for platform in ctx.env.TARGET_PLATFORMS:
        ctx.env = ctx.all_envs[platform]
        ctx.set_group(ctx.env.PLATFORM_NAME)
        app_elf = '{}/pebble-app.elf'.format(ctx.env.BUILD_DIR)
        ctx.pbl_build(source=ctx.path.ant_glob('src/c/**/*.c'), target=app_elf, bin_type='app')
        binaries.append({'platform': platform, 'app_elf': app_elf})
    ctx.env = cached_env

    js = ctx.path.ant_glob(['src/pkjs/**/*.js']) + [_write_build_flags(ctx), _write_demo(ctx)]
    ctx.set_group('bundle')
    ctx.pbl_bundle(binaries=binaries, js=js, js_entry_file='src/pkjs/index.js')
