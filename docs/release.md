# Making a release

```
release/build.sh 0.1.0        # needs bwrap, no root and no Docker; writes to build/release
```

It builds the committed state in an Ubuntu 24.04 folder, runs the tests, and checks that the programs run on that system, that every adapter fpvNOW
knows is in the USB rule, and that no path of your computer is in the package. Then it writes the files of a release:

| File | What for |
|---|---|
| `fpvnow_installer.desktop`, `get.sh` | the icon that downloads and starts the installer |
| `fpvnow-linux-x86_64.tar.gz`, `sha256sums.txt` | the package |
| `fpvnow-source.tar.gz` | the source with its submodules, which the GPL asks for |

The names have no version in them: the installer's links go to the newest release.

Before publishing, try the package on a PC and a Steam Deck, analog and digital, and on the Deck also with its built-in card.
The artwork is drawn by `art/make.py`: the logo, the icon, the pictures for a Steam library and the menu's prop and paint (`src/propwash_art.h`) (its first lines say which Python packages it needs).
