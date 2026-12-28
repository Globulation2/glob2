"""Build identities: no host probes and no persistent global option state."""
from pathlib import Path
import json
import os
import platform
import tempfile


PACKAGE_VERSION = "0.11.10.0"

def enabled(value):
    return str(value).lower() in ('1', 'true', 'yes', 'on')


def build_identity(arguments, host=None):
    size_profile = arguments.get('size_optimization', 'none')
    if size_profile not in ('none', 'gc', 'lto', 'size'):
        raise ValueError('size_optimization must be none, gc, lto, or size')
    target = arguments.get('target', 'native')
    retain_symbols = enabled(arguments.get('retain_symbols', 0))
    if retain_symbols and (target != 'native' or not enabled(arguments.get('release', 0))):
        raise ValueError('retain_symbols requires a native release build')
    from dev_build import development_identity
    development = development_identity(arguments, target, enabled(arguments.get('release', 0)), enabled(arguments.get('profile', 0)))
    if size_profile != 'none' and target != 'native':
        raise ValueError('size_optimization experiments require a native release build')
    if target not in ('native', 'web', 'android', 'ios'):
        raise ValueError('target must be native, web, android, or ios')
    if target != 'web' and 'web_legacy_gl' in arguments:
        raise ValueError('web_legacy_gl requires target=web')
    recording_codec = arguments.get('recording_codec', 'h264')
    if recording_codec not in ('h264', 'vp9', 'av1'):
        raise ValueError('recording_codec must be h264, vp9, or av1')
    if recording_codec != 'h264' and (
            target != 'native' or (host or platform.system().lower()) != 'linux'
            or enabled(arguments.get('mingw', 0))
            or arguments.get('role', 'client') != 'client'):
        raise ValueError('WebM recording builds currently support native Linux clients only')
    if 'mingwcross' in arguments:
        raise ValueError('mingwcross was removed; build Windows natively under MSYS2 with mingw=1')
    # server=0 is still accepted so existing client commands keep working.
    if enabled(arguments.get('server', 0)):
        raise ValueError('server=1 (the YOG lobby server) was removed; build role=client or role=relay')
    role = arguments.get('role', 'client')
    if role not in ('client', 'relay'):
        raise ValueError('role must be client or relay')
    china = enabled(arguments.get('china', 0))
    if china and (target == 'web' or role != 'client'):
        raise ValueError('china=1 supports native and mobile clients only')
    amazon = enabled(arguments.get('amazon', 0))
    if amazon and (target != 'android' or role != 'client' or china or not enabled(arguments.get('release', 0))):
        raise ValueError('amazon=1 supports only the standard Android release client')
    if target in ('android', 'ios'):
        if role != 'client' or enabled(arguments.get('mingw', 0)):
            raise ValueError('mobile targets support only the client role and their own cross compiler')
        if enabled(arguments.get('profile', 0)):
            raise ValueError('mobile profiling uses platform sampling tools; use release=1 with symbols')
        architecture = arguments.get('arch', 'arm64-v8a' if target == 'android' else 'arm64')
        valid = ('arm64-v8a', 'armeabi-v7a', 'x86_64') if target == 'android' else ('arm64',)
        if architecture not in valid:
            raise ValueError(f'{target} arch must be one of {", ".join(valid)}')
        environment = arguments.get('environment', 'device')
        if environment not in ('device', 'simulator') or (target == 'android' and environment != 'device'):
            raise ValueError('environment must be device, or simulator for iOS')
        if target == 'android':
            api = str(arguments.get('api', '24'))
            if not api.isdecimal() or int(api) < 24:
                raise ValueError('Android api must be an integer >= 24')
        else:
            api = str(arguments.get('deployment', '15.0'))
            import re
            if not re.fullmatch(r'\d+\.\d+', api) or tuple(map(int, api.split('.'))) < (15, 0):
                raise ValueError('iOS deployment must be a major.minor version >= 15.0')
        identity = {'target': target, 'role': role, 'toolchain': target,
                'mode': 'release' if enabled(arguments.get('release', 0)) else 'debug',
                'arch': architecture, 'environment': environment, 'api': api}
        if china:
            identity['china'] = True
        if amazon:
            identity['amazon'] = True
        from client_features import resolve
        identity.update(resolve(arguments))
        identity.update(development)
        return identity
    if target == 'web' and (role != 'client' or enabled(arguments.get('mingw', 0))):
        raise ValueError('web supports only the client role and cannot use a native cross compiler')
    toolchain = 'mingw' if enabled(arguments.get('mingw', 0)) else (host or platform.system().lower())
    if target == 'web':
        toolchain = 'emscripten'
    mode = 'profile' if enabled(arguments.get('profile', 0)) else ('release' if enabled(arguments.get('release', 0)) else 'debug')
    perf = enabled(arguments.get('perf', 0))
    level = str(arguments.get('opt', '2'))
    if level not in ('2', '3'):
        raise ValueError('opt must be 2 or 3')
    if level != '2' and not perf:
        raise ValueError('opt selects the optimization level of a perf=1 build')
    if perf:
        if mode != 'debug' or any(development.get(key) for key in ('dev_fast', 'compile_profile')) or target != 'native':
            raise ValueError('perf=1 is a native measurement build; it excludes release, profile, dev_fast and compile_profile=core')
        mode = 'perf'
    if development.get('compile_profile') and role != 'client':
        raise ValueError('compile_profile=core applies to the client role only')
    native_wss = target == 'native' and role == 'client' and enabled(arguments.get('wss', 1))
    identity = {'target': target, 'role': role, 'toolchain': toolchain, 'mode': mode,
                'native_wss': native_wss}
    if target == 'web':
        legacy = str(arguments.get('web_legacy_gl', '1'))
        if legacy not in ('0', '1'):
            raise ValueError('web_legacy_gl must be 0 or 1')
        if legacy == '0': identity['web_legacy_gl'] = False
    if recording_codec != 'h264':
        identity['recording_codec'] = recording_codec
    if perf:
        identity['opt'] = int(level)
    if retain_symbols:
        identity['retain_symbols'] = True
    if size_profile != 'none':
        if mode != 'release' or toolchain not in ('linux', 'mingw'):
            raise ValueError('size_optimization experiments require a Linux or MinGW release build')
        identity['size_optimization'] = size_profile
    if enabled(arguments.get('lean_images', 0)):
        if target != 'native' or toolchain not in ('linux', 'mingw') or role != 'client' or not enabled(arguments.get('release', 0)):
            raise ValueError('lean_images requires a native Linux or MinGW release client')
        identity['lean_images'] = True
    if china:
        identity['china'] = True
    if role == 'client':
        from client_features import resolve
        identity.update(resolve(arguments))
        import edition
        identity.update(edition.resolve(arguments, target))
        identity['client_features'] = edition.client_features(identity, identity['client_features'])
    elif 'edition' in arguments:
        raise ValueError('edition applies to the client role only')
    identity.update(development)
    return identity


def default_directory(identity):
    if identity.get('recording_codec'):
        base = dict(identity); del base['recording_codec']
        return default_directory(base) / ('recording-' + identity['recording_codec'])
    if identity.get('web_legacy_gl') is False:
        base = dict(identity); del base['web_legacy_gl']
        return default_directory(base) / 'direct'
    import edition
    edition_name = edition.directory_name(identity)
    if edition_name:
        base = dict(identity); del base['edition']
        from client_features import resolve
        base['client_features'] = resolve(dict(target=identity['target'], release=identity['mode'] == 'release',
                                               client_profile=identity['client_profile'],
                                               distribution=identity['distribution']))['client_features']
        return default_directory(base) / edition_name
    from client_features import directory_suffix
    feature_suffix = directory_suffix(identity)
    if feature_suffix:
        from client_features import resolve
        base = dict(identity)
        base.update(resolve({'target': identity['target'], 'release': identity['mode'] == 'release',
                             'china': identity.get('china', False), 'amazon': identity.get('amazon', False)}))
        return default_directory(base) / feature_suffix
    from dev_build import DEVELOPMENT_KEYS
    suffix = [key + '-' + str(identity[key]).lower() for key in DEVELOPMENT_KEYS if key in identity]
    if suffix:
        base = {key: value for key, value in identity.items() if key not in DEVELOPMENT_KEYS}
        return default_directory(base) / ('dev-' + '-'.join(suffix))
    if identity['target'] in ('android', 'ios'):
        path = (Path('build') / identity['toolchain'] / identity['environment'] /
                identity['arch'] / identity['api'] / identity['role'] / identity['mode'])
        if identity.get('china'):
            return path / 'china'
        return path / 'amazon' if identity.get('amazon') else path
    role = identity['role']
    if role == 'client' and identity['target'] == 'native' and not identity['native_wss']:
        role += '-tcp'
    path = Path('build') / identity['toolchain'] / role / identity['mode']
    if identity.get('opt', 2) != 2:
        path /= 'o' + str(identity['opt'])
    if identity.get('size_optimization'):
        path /= 'size-' + identity['size_optimization']
    if identity.get('lean_images'):
        path /= 'lean-images'
    if identity.get('retain_symbols'):
        path /= 'retain-symbols'
    return path / 'china' if identity.get('china') else path


def write_if_changed(path, content):
    path = Path(path)
    if path.exists() and path.read_text() == content:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary = tempfile.mkstemp(dir=path.parent, prefix=path.name + '.')
    try:
        with os.fdopen(fd, 'w') as output:
            output.write(content)
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def prepare_directory(path, identity):
    path = Path(path)
    path.mkdir(parents=True, exist_ok=True)
    marker = path / 'identity.json'
    content = json.dumps(identity, sort_keys=True, indent=2) + '\n'
    # Exclusive creation prevents incompatible simultaneous configurations sharing outputs.
    try:
        with marker.open('x') as output:
            output.write(content)
    except FileExistsError:
        if marker.read_text() != content:
            raise ValueError(f'{path} belongs to another build configuration; choose a different --build directory')
    # Tools and people read which sources a directory holds without parsing identity.json.
    write_if_changed(path / 'profile.json', json.dumps(
        {'compile_profile': identity.get('compile_profile', 'full')}, sort_keys=True, indent=2) + '\n')
    return path


class BuildLock:
    """Serialize writers of one identity while allowing other identities to build."""
    def __init__(self, directory):
        self.file = (Path(directory) / '.build-lock').open('a+b')
        try:
            if os.name == 'nt':
                import msvcrt
                self.file.seek(0)
                if not self.file.read(1):
                    self.file.write(b'0')
                    self.file.flush()
                self.file.seek(0)
                msvcrt.locking(self.file.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(self.file.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            self.file.close()
            raise ValueError(f'Another build is using {directory}; wait or choose a different --build directory') from None

    def close(self):
        if not self.file.closed:
            self.file.close()

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()
