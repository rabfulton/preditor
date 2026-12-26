# preditor

`preditor` is a minimal GTK3 image previewer in plain C with lightweight editing tools.
It keeps the UI out of the way: no toolbar, fast keyboard and mouse workflows, and a focused right-click menu. The most basic common image edits such as rotating and flipping are just a keypress away. Croping is a simple drag to select and `enter` to save the result.

![Preditor screenshot](screenshots/screenshot.png)

## Highlights

- Open images at 100% when they fit, otherwise fit-to-window
- Navigate images in the same folder (`Left`/`Right`, `p`/`n`)
- Move an image to Trash with `Delete` and either quit or open the next image
- Zoom with wheel and keys (`=`, `+`, `-`, `_`, `0`)
- Crop with left-drag, move selection by dragging inside the box
- Export (`s`, `Enter`, right-click `export...`) and overwrite (`Ctrl+s`)
- Rotate (`r`), flip horizontal (`h`), flip vertical (`v`)
- Copy image (`Ctrl+c` or menu) and copy sampled color from right-click point
- Open current image in external editor (`e`), quit (`q`/`Esc`)
- Persistent settings and editable keybinds

## Install

### Arch Linux / AUR

AUR package page: [preditor](https://aur.archlinux.org/packages/preditor)

Using an AUR helper (example with `yay`):

```bash
yay -S preditor
```

### Debian / Ubuntu (`.deb`)

Install a release artifact:

```bash
sudo apt install ./preditor_<version>_<arch>.deb
```

### Fedora / RHEL / openSUSE (`.rpm`)

Install a release artifact:

```bash
sudo dnf install ./preditor-<version>-1.<arch>.rpm
```

## Usage

If installed from AUR/`.deb`/`.rpm`:

```bash
preditor /path/to/image.png
```

### Instance modes

- Default: multi-instance (each launch opens a separate process/window)
- Optional: true single-instance (new opens replace the image in the existing window)

Use single-instance mode explicitly:

```bash
preditor --single-instance /path/to/image.png
```

### Set as default image viewer (Linux)

Packages and `make install` already install `preditor.desktop`.
Set it as default for common image MIME types:

```bash
xdg-mime default preditor.desktop image/png
xdg-mime default preditor.desktop image/jpeg
xdg-mime default preditor.desktop image/webp
xdg-mime default preditor.desktop image/gif
xdg-mime default preditor.desktop image/bmp
xdg-mime default preditor.desktop image/tiff
```

Verify:

```bash
xdg-mime query default image/png
```

If you want single-instance behavior from your file manager, set the associated open command to include `--single-instance`.

## Controls (Default)

### Navigation and view
- `Left`, `p`: previous image
- `Right`, `n`: next image
- `=`, `+`: zoom in
- `-`, `_`: zoom out
- `0`: zoom 100%

### Editing and save
- Left-click drag: create crop region
- Left-drag inside crop: move crop region
- `s`, `Enter`: export (file chooser)
- `Ctrl+s`: overwrite current file
- `Delete`: move the current file to Trash and quit by default
- `r`: rotate 90° clockwise
- `h`: flip horizontally
- `v`: flip vertically

### Clipboard and app
- `Ctrl+c`: copy image to clipboard
- Right-click `copy color`: copy color at click point
- `e`: open in editor and exit
- `q`, `Esc`: quit

## Settings

Right-click the image and choose **settings**. **Save** applies changes from both tabs.

### General

Under **After deleting**, choose **Quit** (default) or **Open next image**.
`Delete` moves the file to the desktop Trash immediately, without a confirmation prompt.
In **Open next image** mode, Preditor opens the next readable image in filename order
and quits at the end of the folder. Release the key before deleting another image.
If the file has changed or Trash is unavailable, Preditor shows an error and keeps the image open.

You can also adjust the following options.

- Remember window position
- Remember window size (implies fit behavior on startup)
- Startup zoom (`Automatic`, `Fit to window`, `100%`)
- External editor command
- Color copy format (`hex`, `rgb`, `rgba`, or template with `{r}`, `{g}`, `{b}`, `{a}`, `{hex}`)

### Shortcuts

Select a field and press the new shortcut. `Backspace` clears a binding.
To restore deletion, select **Move to Trash** and press `Delete`.

Settings are stored in:

```text
~/.config/preditor/config.ini
```
## Dependencies

Runtime:
- `gtk3`
- `gdk-pixbuf2`

Build:
- `gcc` (or `cc`)
- `make`
- `pkg-config`

## Build

```bash
make
```

Debug build:

```bash
make debug
```

Release build:

```bash
make release
```

Run the tests with a GTK display available. They use temporary images, preferences and Trash.

```bash
make test
```

## License

MIT

## Other Useful Projects

- A browser and launcher for locally stored films and tv shows [ReelVault](https://github.com/rabfulton/ReelVault)
- A lightweight speech to text implementation [Auriscribe](https://github.com/rabfulton/Auriscribe)
- A full featured AI application [ChatGTK](https://github.com/rabfulton/ChatGTK)
- A Markdown notes application for your system tray [TrayMD](https://github.com/rabfulton/TrayMD)
- Try my AI panel plugin for XFCE [XFCE Ask](https://github.com/rabfulton/xfce-ask)
