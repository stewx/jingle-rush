#!/usr/bin/env python3
"""Pack the native build into an AtGames Legends Ultimate .UCE add-on.

Runs inside the xmas-taxi-alu Docker image (needs mksquashfs, mke2fs, debugfs).

UCE layout (matches the community packers ultimate_addon / alu_auto_builder):
  [squashfs image, zero-padded to a 4096-byte boundary]
  [16 bytes  MD5 of the padded squashfs]
  [32 bytes  zero]
  [16 bytes  MD5 of the save image]
  [4 MiB ext4 save partition with empty upper/ and work/ dirs (overlay for writes)]

Default: a dev UCE whose emu/ .so is the LAN loader (fetches the newest core from the dev PC
and streams logs to it), with the game bundled as a fallback.
--release: no loader and no network use: the game core itself is emu/xmas_taxi_libretro.so.
Written to build/alu/release/JingleRush.UCE.
"""
import hashlib, os, shutil, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BUILD = os.path.join(ROOT, 'build', 'alu')  # where build_alu.sh puts the .so files
RELEASE = '--release' in sys.argv[1:]
OUT = os.path.join(BUILD, 'release') if RELEASE else BUILD
STAGE = os.path.join(OUT, 'stage')
SAVE_SIZE = 4 * 1024 * 1024

CARTRIDGE_XML = """<?xml version="1.0" encoding="UTF-8"?>
<byog_cartridge version="1.0">
\t<title>Jingle Rush</title>
\t<desc>Deliver presents across a snowy town before Christmas! Homebrew arcade racer.</desc>
\t<boxart file="boxart/boxart.png" ext="png" />
</byog_cartridge>
"""


def run(*cmd):
    print('$', ' '.join(cmd))
    subprocess.run(cmd, check=True)


def main():
    binary = os.path.join(BUILD, 'xmas_taxi_libretro.so')
    # 222x306 portrait, like the community add-on UCEs (made from content/images/poster.png)
    boxart = os.path.join(ROOT, 'tools', 'alu', 'boxart.png')
    if not os.path.exists(binary):
        sys.exit('build the binary first (tools/alu/build_alu.sh)')
    os.makedirs(OUT, exist_ok=True)
    shutil.rmtree(STAGE, ignore_errors=True)
    for d in ('boxart', 'emu', 'roms', 'save'):
        os.makedirs(os.path.join(STAGE, d))
    if RELEASE:
        # the game core straight under retroplayer: no loader, no network
        shutil.copy(binary, os.path.join(STAGE, 'emu', 'xmas_taxi_libretro.so'))
        rom_note = "Jingle Rush: the game is emu/xmas_taxi_libretro.so; this file gives retroplayer something to load.\n"
    else:
        # retroplayer loads the LAN dev loader, which runs the newest core from the dev PC when
        # tools/alu/lan_server.cjs is up, else this bundled copy of the game
        shutil.copy(os.path.join(BUILD, 'xmas_taxi_loader.so'), os.path.join(STAGE, 'emu', 'xmas_taxi_libretro.so'))
        # NOT in emu/ and not *.so: retroplayer loads the first .so it finds in emu/ (it ran the
        # game directly instead of the loader when both were there)
        os.makedirs(os.path.join(STAGE, 'game'), exist_ok=True)
        shutil.copy(binary, os.path.join(STAGE, 'game', 'xmas_taxi_game.bin'))
        rom_note = "Jingle Rush: the game is game/xmas_taxi_game.bin (started by the loader emu/xmas_taxi_libretro.so); this file gives retroplayer something to load.\n"
    shutil.copy(os.path.join(ROOT, 'tools', 'alu', 'exec.sh'), os.path.join(STAGE, 'exec.sh'))
    with open(os.path.join(STAGE, 'exec.sh'), 'rb') as f:
        data = f.read().replace(b'\r\n', b'\n')  # never ship CRLF to a /bin/sh
    with open(os.path.join(STAGE, 'exec.sh'), 'wb') as f:
        f.write(data)
    with open(os.path.join(STAGE, 'cartridge.xml'), 'w', newline='\n') as f:
        f.write(CARTRIDGE_XML)
    shutil.copy(boxart, os.path.join(STAGE, 'boxart', 'boxart.png'))
    shutil.copy(boxart, os.path.join(STAGE, 'title.png'))  # a real file, like the working community UCEs
    with open(os.path.join(STAGE, 'roms', 'santa.taxi'), 'w') as f:
        f.write(rom_note)
    # match the working community UCEs: dirs 0777, files 0755
    for root, dirs, files in os.walk(STAGE):
        for d in dirs:
            os.chmod(os.path.join(root, d), 0o777)
        for f in files:
            if not os.path.islink(os.path.join(root, f)):
                os.chmod(os.path.join(root, f), 0o755)
    os.chmod(STAGE, 0o777)

    # 1. squashfs
    sq = os.path.join(OUT, 'cart.squashfs')
    if os.path.exists(sq):
        os.remove(sq)
    run('mksquashfs', STAGE, sq, '-comp', 'gzip', '-b', '262144', '-force-uid', '12', '-force-gid', '12', '-noappend', '-nopad')
    with open(sq, 'rb') as f:
        sqdata = f.read()
    sqdata += b'\0' * ((-len(sqdata)) % 4096)

    # 2. save partition (ext4) with world-writable overlay dirs owned by uid/gid 12
    savedir = os.path.join(OUT, 'savefs')
    shutil.rmtree(savedir, ignore_errors=True)
    os.makedirs(os.path.join(savedir, 'upper'))
    os.makedirs(os.path.join(savedir, 'work'))
    saveimg = os.path.join(OUT, 'save.img')
    if os.path.exists(saveimg):
        os.remove(saveimg)
    with open(saveimg, 'wb') as f:
        f.truncate(SAVE_SIZE)
    run('mke2fs', '-q', '-F', '-t', 'ext4', '-d', savedir, saveimg)
    for item in ('upper', 'work'):
        run('debugfs', '-w', '-R', 'sif %s mode 040777' % item, saveimg)
        run('debugfs', '-w', '-R', 'sif %s uid 12' % item, saveimg)
        run('debugfs', '-w', '-R', 'sif %s gid 12' % item, saveimg)
    with open(saveimg, 'rb') as f:
        savedata = f.read()
    assert len(savedata) == SAVE_SIZE

    # 3. assemble
    uce = os.path.join(OUT, 'JingleRush.UCE')
    with open(uce, 'wb') as f:
        f.write(sqdata)
        f.write(hashlib.md5(sqdata).digest())
        f.write(b'\0' * 32)
        f.write(hashlib.md5(savedata).digest())
        f.write(savedata)
    print('built %s (%.1f MB)' % (uce, os.path.getsize(uce) / 1e6))


if __name__ == '__main__':
    main()
