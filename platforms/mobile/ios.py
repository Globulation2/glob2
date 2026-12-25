#!/usr/bin/env python3
"""Generate an Xcode app project; CMake (cmake/mobile.cmake) compiles the shared game core."""
import argparse
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
from dev_paths import dependency_prefix
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'buildsys'))
from build_layout import PACKAGE_VERSION, build_identity, default_directory, write_if_changed
from dev_build import dependency_identity
from ios_release import marketing_version
import official_instance
from mobile_toolchain import ROOT, discover
from sources import INCLUDE_DIRECTORIES
from apple_localizations import localization_files

BUNDLE_ID = 'org.globulation2.glob2'


def cmake_quote(value):
    return '"'+str(value).replace('\\','/').replace('"','\\"').replace('$','\\$').replace(';','\\;')+'"'


def localized_resource_lines(resource_root):
    # Xcode retains a source's .lproj directory automatically. Adding it to
    # PACKAGE_LOCATION produces th.lproj/th.lproj in the actual app bundle.
    directories = sorted(Path(resource_root).glob('*.lproj'))
    if not directories:
        raise ValueError('Missing Apple localization: ' + str(resource_root))
    lines = []
    for resource in localization_files(directories):
        lines += ['target_sources(Glob2 PRIVATE ' + cmake_quote(resource) + ')',
                  'set_source_files_properties(' + cmake_quote(resource) +
                  ' PROPERTIES MACOSX_PACKAGE_LOCATION Resources)']
    return lines


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command',choices=['configure','build','install','launch'])
    parser.add_argument('--environment',default='simulator',choices=['device','simulator'])
    parser.add_argument('--release',action='store_true')
    parser.add_argument('--sprite-packing', choices=('auto','legacy','webp','video'), default='auto')
    parser.add_argument('--script-tests',action='store_true',help='Build the separate production scripting test app')
    parser.add_argument('--mobile-deps',type=Path,help='Read-only dependency prefix to reuse')
    parser.add_argument('--china',action='store_true',help='Package the China local-play client')
    parser.add_argument('--build-number',default='1',help='Numeric CFBundleVersion for this build')
    parser.add_argument('--jobs',type=int,default=8,help='Maximum parallel compile jobs')
    parser.add_argument('--developer-dir')
    signing=parser.add_mutually_exclusive_group()
    signing.add_argument('--team',help='Local Apple development team for device signing')
    signing.add_argument('--unsigned',action='store_true',help='Build an unsigned device app without credentials (not installable)')
    parser.add_argument('--device',help='Exact simulator or device identifier for install/launch')
    parser.add_argument('--simulator-set',default=str(ROOT/'build/mobile-tools/ios-simulators'),
                        help='Isolated simulator device set for install/launch')
    parser.add_argument('--cmake',default='cmake')
    parser.add_argument('--allow-missing-sdl-gpu',action='store_true',
                        help='Package a device build without Metal SDL GPU shaders (portable SDL only); never silent')
    args=parser.parse_args()
    release_marketing_version=marketing_version(PACKAGE_VERSION)
    if not args.build_number.isdecimal() or int(args.build_number) < 1:
        raise ValueError('--build-number must be a positive integer')
    if args.jobs < 1:
        raise ValueError('--jobs must be positive')
    if args.command=='install' and args.environment=='device' and args.unsigned:
        raise ValueError('An unsigned iOS device app cannot be installed; rebuild with --team and a local signing identity/profile')
    # Reject incomplete requests before probing SDKs or compiling the core.
    if args.command in ('configure','build') and args.environment=='device' and not (args.team or args.unsigned):
        raise ValueError('Device packaging needs --team with a local signing identity/profile, or --unsigned for compilation without credentials')
    if args.command in ('install','launch') and not args.device:
        raise ValueError('--device is required; never choose an arbitrary device')
    options={'target':'ios','environment':args.environment,'release':int(args.release),'china':int(args.china)}
    if args.developer_dir: options['developer_dir']=args.developer_dir
    identity=build_identity(options);discover(identity,options)
    output=ROOT/default_directory(identity)
    product='Glob2ScriptTests' if args.script_tests else 'Glob2'
    bundle_id=BUNDLE_ID+'.script-tests' if args.script_tests else BUNDLE_ID
    project=output/('xcode-script-tests' if args.script_tests else 'xcode-project');configuration='Release' if args.release else 'Debug'
    sdk='iphonesimulator' if args.environment=='simulator' else 'iphoneos'
    app=project/'build'/(configuration+'-'+sdk)/(product+'.app')
    (output/'tmp').mkdir(parents=True,exist_ok=True)
    env=dict(os.environ,TMPDIR=str(output/'tmp'),TMP=str(output/'tmp'),TEMP=str(output/'tmp'))
    if args.developer_dir: env['DEVELOPER_DIR']=args.developer_dir
    if args.command in ('install','launch'):
        if args.environment=='simulator':
            command=['xcrun','simctl','--set',str(Path(args.simulator_set).resolve()),args.command,args.device,str(app) if args.command=='install' else bundle_id]
        else:
            command=['xcrun','devicectl','device']+(['install','app','--device',args.device,str(app)] if args.command=='install' else ['process','launch','--device',args.device,bundle_id])
        subprocess.run(command,env=env,check=True);return
    triplet='glob2-arm64-ios'+('-simulator' if args.environment=='simulator' else '')
    # Fingerprint the toolchain with the dependency identity, as dependencies.py and the
    # CMake bridge do; the full identity names a store entry nothing builds outside release.
    dependencies=dependency_identity(identity)
    prefix=args.mobile_deps.resolve() if args.mobile_deps else dependency_prefix(ROOT, dependencies, discover(dependencies,options)['fingerprint'])
    if not (prefix/'manifest.json').exists(): raise ValueError('Build iOS dependencies first with platforms/mobile/dependencies.py --target ios --environment '+args.environment)
    command=[sys.executable,str(ROOT/'tools/dev_build.py')]+[str(k)+'='+str(v) for k,v in options.items()]+['mobile_deps='+str(prefix),'-j'+str(args.jobs)]
    if args.script_tests: command += ['ios-tests']
    subprocess.run(command,cwd=ROOT,env=env,check=True)
    import renderer_shaders
    # SDL GPU on iOS needs offline Metal libraries (the pinned SDL GPU does not
    # support the Simulator at all). Device packages fail rather than silently
    # shipping without it, unless the build explicitly opts out.
    sdl_gpu_missing=renderer_shaders.missing_sdl_gpu_shaders(output/'shaders','ios')
    if args.environment=='device' and sdl_gpu_missing:
        if not args.allow_missing_sdl_gpu:
            renderer_shaders.require_sdl_gpu_shaders(output/'shaders','ios')
        print('WARNING: packaging iOS without SDL GPU Metal shaders (--allow-missing-sdl-gpu): '+sdl_gpu_missing[0],file=sys.stderr)
    elif args.environment=='simulator' and sdl_gpu_missing:
        print('Note: iOS Simulator packages have no SDL GPU (unsupported by pinned SDL GPU).',file=sys.stderr)
    project.mkdir(parents=True,exist_ok=True)
    info=plistlib.loads((ROOT/'platforms/mobile/ios/Info.plist.in').read_bytes())
    if info['CFBundleIdentifier'] != BUNDLE_ID:
        raise ValueError('iOS Info.plist bundle ID does not match the Xcode project')
    info['CFBundleIdentifier']=bundle_id
    info['CFBundleExecutable']=product
    info['CFBundleName']='Glob2 Script Tests' if args.script_tests else info['CFBundleName']
    info['CFBundleVersion']=args.build_number
    info['CFBundleShortVersionString']=release_marketing_version
    info.setdefault('CFBundleDevelopmentRegion', 'en')
    if args.china:
        # The China edition builds without online play, so it claims no invite links.
        info.pop('CFBundleURLTypes',None)
    write_if_changed(project/'Info.plist',plistlib.dumps(info).decode())
    manifest=json.loads((prefix/'manifest.json').read_text())
    include=[output/'include',prefix/'include',prefix/'include/SDL3']+[ROOT/p for p in INCLUDE_DIRECTORIES]
    libraries=[output/('lib/libglob2-script-tests.a' if args.script_tests else 'lib/libglob2.a')]+[prefix/p for p in manifest['archives']]
    # Resolved by the CMake bridge (mobile-configure): usually the shared dependency store.
    recording_prefix=Path((output/'recording-prefix.txt').read_text().strip())
    libraries += [recording_prefix/'lib'/('lib'+name+'.a') for name in ('avformat','avcodec','swscale','swresample','avutil','x264')]
    lines=['cmake_minimum_required(VERSION 3.24)','project(Glob2 LANGUAGES C CXX OBJC OBJCXX'+('' if args.china else ' Swift')+')',
        'set(CMAKE_CXX_STANDARD 20)', 'set(CMAKE_CXX_STANDARD_REQUIRED ON)',
        'add_executable(Glob2 MACOSX_BUNDLE '+cmake_quote(ROOT/('platforms/mobile/ios/ScriptTests.mm' if args.script_tests else 'src/app/Glob2.cpp'))+')',
        'install(TARGETS Glob2 BUNDLE DESTINATION Applications)',
        'target_compile_definitions(Glob2 PRIVATE HAVE_CONFIG_H)',
        'target_include_directories(Glob2 PRIVATE '+' '.join(map(cmake_quote,include))+')',
        'add_custom_target(Glob2Core COMMAND '+' '.join(map(cmake_quote,command))+' WORKING_DIRECTORY '+cmake_quote(ROOT)+' VERBATIM)',
        'add_dependencies(Glob2 Glob2Core)',
        'target_link_libraries(Glob2 PRIVATE '+' '.join(map(cmake_quote,libraries))+')',
        'target_link_options(Glob2 PRIVATE -ObjC)',
        'set_target_properties(Glob2 PROPERTIES XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER '+BUNDLE_ID+' XCODE_ATTRIBUTE_INSTALL_PATH /Applications XCODE_ATTRIBUTE_SKIP_INSTALL NO XCODE_ATTRIBUTE_GCC_GENERATE_DEBUGGING_SYMBOLS YES XCODE_ATTRIBUTE_DEBUG_INFORMATION_FORMAT "dwarf-with-dsym")',
        'set_target_properties(Glob2 PROPERTIES MACOSX_BUNDLE_INFO_PLIST '+cmake_quote(project/'Info.plist')+' XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2")']
    # Associated domain of the official instance (buildsys/official_instance.py); none
    # for the China edition, which has no online play.
    entitlements=plistlib.loads((ROOT/'platforms/mobile/ios/Glob2.entitlements').read_bytes())
    if args.china:
        entitlements.pop('com.apple.developer.associated-domains',None)
    else:
        entitlements['com.apple.developer.associated-domains']=['applinks:'+official_instance.host(official_instance.origin())]
        # Declared Age Range (iOS 26+): the age signal for social features
        # (src/app/AgeGate.h). The framework is weak: older systems run without
        # it and ask the game's own age question. The App ID needs the Declared
        # Age Range capability for signing. The China edition has no online
        # play and keeps the C++ fallback (always "unavailable").
        entitlements['com.apple.developer.declared-age-range']=True
        lines += ['target_sources(Glob2 PRIVATE '+cmake_quote(ROOT/'platforms/apple/AgeSignal.swift')+')',
                  'set_target_properties(Glob2 PROPERTIES XCODE_ATTRIBUTE_SWIFT_VERSION 5.0)',
                  'target_link_options(Glob2 PRIVATE -Wl,-weak_framework,DeclaredAgeRange)']
    write_if_changed(project/'Glob2.entitlements',plistlib.dumps(entitlements).decode())
    lines.append('set_target_properties(Glob2 PROPERTIES XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS '+cmake_quote(project/'Glob2.entitlements')+')')
    if args.script_tests:
        import hashlib
        provenance = {'revision': subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),
                      'dirty': bool(subprocess.check_output(['git','status','--porcelain'],cwd=ROOT,text=True).strip()),
                      'identity': identity, 'toolchain': manifest['toolchain'],
                      'fixtureHashes': {p.relative_to(ROOT).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                                        for p in sorted((ROOT/'test/fixtures/javascript').rglob('*')) if p.is_file()}}
        metadata = project/'scripting-build.json'
        write_if_changed(metadata,json.dumps(provenance,indent=2)+'\n')
        lines += ['target_sources(Glob2 PRIVATE '+cmake_quote(metadata)+')',
                  'set_source_files_properties('+cmake_quote(metadata)+' PROPERTIES MACOSX_PACKAGE_LOCATION Resources)']
    # Xcode compiles the catalog and merges its icon metadata into Info.plist.
    icons=ROOT/'platforms/mobile/ios/Assets.xcassets'
    lines += [
        'target_sources(Glob2 PRIVATE '+cmake_quote(icons)+')',
        'set_source_files_properties('+cmake_quote(icons)+' PROPERTIES MACOSX_PACKAGE_LOCATION Resources)',
        'set_target_properties(Glob2 PROPERTIES XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME AppIcon)']
    lines += localized_resource_lines(ROOT / 'platforms/mobile/ios')
    sys.path.insert(0, str(ROOT / 'buildsys'))
    from moltenvk import prepare as prepare_moltenvk
    compute_framework, compute_license = prepare_moltenvk('ios', output, args.environment)
    lines += ['set_property(TARGET Glob2 PROPERTY XCODE_EMBED_FRAMEWORKS '+cmake_quote(compute_framework)+')',
              'set_target_properties(Glob2 PROPERTIES XCODE_EMBED_FRAMEWORKS_CODE_SIGN_ON_COPY YES XCODE_EMBED_FRAMEWORKS_REMOVE_HEADERS_ON_COPY YES)',
              'set_property(TARGET Glob2 APPEND PROPERTY BUILD_RPATH "@executable_path/Frameworks")']
    # SDL's iOS HID backend is disabled. Omit its unused CoreBluetooth framework
    # as well, so the app does not advertise unrelated privacy access.
    for framework in ('VideoToolbox','UniformTypeIdentifiers','UIKit','Foundation','AudioToolbox','AuthenticationServices','CoreAudio','AVFoundation','CoreGraphics','CoreHaptics','CoreMotion','CoreMedia','CoreVideo','GameController','Metal','MetricKit','QuartzCore','OpenGLES','Security','SystemConfiguration'):
        lines.append('target_link_libraries(Glob2 PRIVATE "-framework '+framework+'")')
    if args.script_tests:
        lines += ['set_target_properties(Glob2 PROPERTIES XCODE_ATTRIBUTE_CLANG_ENABLE_OBJC_ARC YES)']
        lines += ['target_link_options(Glob2 PRIVATE '+cmake_quote('-Wl,-force_load,'+str(output/'lib/libglob2-script-tests.a'))+')']
    sys.path.insert(0, str(ROOT))
    from tools.package_assets import export_assets
    from runtime_assets import sprite_packing_profile
    packing = sprite_packing_profile(args.sprite_packing, args.release)
    asset_root = output/'runtime-assets'
    export_assets(ROOT, asset_root, platform='ios', optimized=True, lossy=args.release, jobs=args.jobs,
                      terrain_sheets=packing != 'legacy', packed_hd_sprites=packing != 'legacy',
                      video_sprites=packing == 'video')
    import renderer_shaders
    renderer_shaders.install_runtime_shaders(output/'shaders', asset_root/'shaders')
    shutil.copytree(recording_prefix/'share/licenses/recording',asset_root/'licenses/recording',dirs_exist_ok=True)
    notice=asset_root/'licenses/MoltenVK'
    notice.mkdir(parents=True,exist_ok=True)
    shutil.copy2(compute_license,notice/'LICENSE')
    resource_roots = [(asset_root, folder) for folder in ('data','maps','campaigns','scripts','licenses','shaders')]
    if args.script_tests:
        resource_roots += [(ROOT / 'content', 'games')] + [(ROOT, folder) for folder in ('test/fixtures','examples/javascript')]
    for resource_root, folder in resource_roots:
        for resource in sorted((resource_root/folder).rglob('*')):
            if resource.is_file():
                lines.append('target_sources(Glob2 PRIVATE '+cmake_quote(resource)+')')
                lines.append('set_source_files_properties('+cmake_quote(resource)+' PROPERTIES MACOSX_PACKAGE_LOCATION '+cmake_quote(resource.relative_to(resource_root).parent)+')')
    if args.script_tests:
        # Rename CMake target tokens only; resource paths such as data/usl/Glob2
        # are source assets and must keep their names.
        import re
        lines=[re.sub(r'(?<=[ (])Glob2(?=[ )])',product,line).replace(BUNDLE_ID,bundle_id) for line in lines]
    write_if_changed(project/'CMakeLists.txt','\n'.join(lines)+'\n')
    configure=[args.cmake,'-G','Xcode','-S',str(project),'-B',str(project/'build'),'-DCMAKE_SYSTEM_NAME=iOS',
        '-DCMAKE_XCODE_ATTRIBUTE_CACHE_ROOT='+str(output/'xcode-cache'),
        '-DCMAKE_XCODE_ATTRIBUTE_SDK_STAT_CACHE_DIR='+str(output/'xcode-cache'),
        '-DCMAKE_XCODE_ATTRIBUTE_GCC_GENERATE_DEBUGGING_SYMBOLS=YES',
        '-DCMAKE_XCODE_ATTRIBUTE_DEBUG_INFORMATION_FORMAT=dwarf-with-dsym',
        '-DCMAKE_CONFIGURATION_TYPES='+configuration,'-DCMAKE_OSX_SYSROOT='+sdk,'-DCMAKE_OSX_ARCHITECTURES=arm64','-DCMAKE_OSX_DEPLOYMENT_TARGET=15.0']
    if args.environment=='simulator' or args.unsigned:
        configure+=['-DCMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED=NO','-DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM=']
    elif args.team:
        configure+=['-DCMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED=YES','-DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM='+args.team]
    else: raise ValueError('Device packaging needs --team with a local signing identity/profile, or --unsigned for compilation without credentials')
    subprocess.run(configure,env=env,check=True)
    print('Xcode project:',project/'build'/(product+'.xcodeproj'))
    if args.command=='build':
        # Xcode archive may leave an app symlink into its temporary archive tree.
        if app.is_symlink(): app.unlink()
        build=[args.cmake,'--build',str(project/'build'),'--config',configuration]
        if args.environment=='device' and args.team:
            build += ['--','-allowProvisioningUpdates']
        subprocess.run(build,env=env,check=True)
        if args.environment=='simulator':
            # Signing is disabled in Xcode to avoid requiring credentials. Seal
            # the completed bundle: the linker-only signature omits resources.
            subprocess.run(['codesign','--force','--sign','-',str(app)],env=env,check=True)
            subprocess.run(['codesign','--verify','--deep','--strict',str(app)],env=env,check=True)
        if args.environment=='device' and not sdl_gpu_missing:
            from asset_bundle import verify_sdl_gpu_shaders
            print('Verified SDL GPU Metal shaders:',verify_sdl_gpu_shaders(lambda relative:(app/'shaders'/relative).read_bytes(),'ios'))

if __name__=='__main__':
    try: main()
    except (ValueError,OSError,subprocess.CalledProcessError) as error:
        print(error,file=sys.stderr);sys.exit(1)
