def can_build(env, platform):
    env.module_add_dependencies("yutrel", ["slang"])
    return not env["disable_3d"]


def configure(env):
    pass


def get_icons_path():
    return "icons"

