from pathlib import Path


def can_build(env, platform):
    luisa_root = Path(__file__).resolve().parents[2] / "thirdparty" / "luisa_compute"
    return (
        env["vulkan"]
        and platform in ("windows", "linuxbsd")
        and env["arch"] == "x86_64"
        and not env.get("use_mingw", False)
        and (luisa_root / "xmake.lua").is_file()
    )


def get_opts(platform):
    from SCons.Variables import BoolVariable

    return [BoolVariable("luisa_rebuild", "Reconfigure and rebuild LuisaCompute with XMake", False)]


def configure(env):
    pass
