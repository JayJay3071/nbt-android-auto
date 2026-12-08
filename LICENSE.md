# Licenses

NBT Android Auto consists of parts under different licenses. [NOTICE.md](NOTICE.md) says which file is under which.

| Part | License |
|---|---|
| Everything that is not listed otherwise: the tree of Valentin Radu's fork (service, sound, controller and cluster lists, iDrive pages, build scripts, documentation), with the NBT-AAD parts by nanaisu and the files based on them | [PolyForm Noncommercial License 1.0.0](LICENSE-PolyForm-Noncommercial-1.0.0.md) |
| Valentin Radu's GPL parts: `nbt_decoder`, everything in `src/carplay/`, `nbt_reset`, the bridge board in `radxa/` and the other files listed in NOTICE.md | [GNU General Public License version 3](LICENSE-GPL-3.0.txt) (`GPL-3.0-only`), with his additional permissions in NOTICE.md |
| This project's own files: the installer, `nbt_cluster`, the earlier sound path kept in source | GNU General Public License version 3 (`GPL-3.0-only`), with the additional permission in NOTICE.md |

**Binary releases** (installer and payload) are distributed under the PolyForm Noncommercial License 1.0.0: free for
private and other noncommercial use, no commercial use (for example selling it or selling it pre-installed). Valentin
Radu's GPL programs are part of them under his
[Additional Permission for Binary Releases](PERMISSION-valinet-binary-releases.txt); `nbt_carplay`, which contains
FAAD2, is conveyed under the GNU General Public License version 3.
