# Vyriz 4.19.0 user guide

## Install and set up

**Quick access.** Right-click a command in a tray submenu and select **Add to quick access**. Right-click a pinned item to remove it. When all six slots are occupied, choose which command to replace. The change is saved immediately. Recent files and temporary commands are excluded.

**Administrator rights.** In **Settings → Capture**, enable **Run as administrator on next launch**, save, exit via the tray and open Vyriz again. This applies to the whole app, including Windows startup. When Windows asks for approval, cancelling starts Vyriz normally. To return to normal privileges, uncheck the option and restart. For Print Screen alone use **Tools → Maintenance → Print Screen for admin windows…**.

Download the ZIP, extract it to a folder you can keep, and run `Vyriz-x64.exe` on 64-bit Windows 10 or 11, or `Vyriz-x86.exe` on 32-bit Windows 10. The welcome dialog offers English, Ukrainian and Russian. Choose Dark, Light or System, then select **Use these settings** or **Customize**. The defaults are English and Dark. To change them later, open **Settings** from the tray icon next to the clock. Double-clicking the icon also opens settings.

The default destination is **Pictures → Vyriz**. **Settings → Capture** controls whether to save to disk, copy to the clipboard, show save notifications, start with Windows, and capture with a right-drag. Copy and save are independent. If right-drag is disabled, use **Region** and drag with the left button.

The main tray menu follows the app’s Dark, Light or System appearance. Open **Capture modes** for the other ways to take a screenshot. **Recent captures** lists files and includes the shortcuts to the output folder and the latest video. **Tools** contains image and project opening, comparisons, sensitive-data review, capture status, recording settings and maintenance.

If you are updating from Kadr, exit it before launching Vyriz. Your preferences, shortcuts and save location carry over. Vyriz opens existing **.kadr** projects and uses **.vyriz** for new projects.

Use **Tray → Tools → Text and search → Search region with Google Lens** to search a selected region. Vyriz first sends it to your selected image host and opens the results in your browser. You can also choose **Search with Google Lens** for a picture under **Recent uploads**. Vyriz shows the upload notice on first use. Click **OK** once to skip it on later searches.

Open **Settings → Displays** to limit interactive capture to the display under the pointer, the primary display, or the display with the active window. **All displays** lets you drag across monitors. **Entire desktop** and **Exact region** still use the complete desktop.

The selection outline alternates two configurable colors. Use **Settings → Highlight** to adjust them. **Save** applies settings and leaves the window open. With **Autosave settings** enabled, Vyriz saves when you switch sections, close settings or restart for an update. With it off, Vyriz asks what to do with unsaved changes. **Ctrl + Alt + G** starts Google Lens region search and is editable in **Hotkeys**. Under **Appearance → Tray commands**, pin up to six actions and choose **Pinned commands first** for a shorter top-level menu.

## Upload screenshots

Open **Settings → Upload**, select **BasePic** or **Kappa**, and enable **Automatically upload screenshots**. The option starts off. Both services are free without an account. BasePic accepts up to 50 MB and Kappa up to 100 MiB per image. Vyriz copies the newest verified direct link when the clipboard stays unchanged. PNG and JPEG upload as saved. A separate PNG is prepared for BMP or TIFF, while your local file keeps the selected format.

Use **Ctrl + Alt + U** or **Tray → Tools → Sharing → Capture and share** to upload a single selected region. The shortcut works with automatic uploads off. The browser link is copied if the clipboard is still available. Change the shortcut under **Settings → Hotkeys**.

Use **Tray → Tools → Sharing → Recent uploads** to open an image or copy its link. The last 20 links remain available after restart. Choose **Delete uploaded image** for BasePic or copy and open the deletion link for Kappa. Anyone with the direct link can view the image. If an upload fails, open **Tools → Sharing → Retry last upload** during the same session and choose BasePic or Kappa. Vyriz reuses the same image and keeps your default host setting.

### Preview before uploading

Use **Tray → Tools → Sharing → Preview and share** to select a region and open it in the editor. Only the selected pixels are brought into the preview. Draw annotations or use **Opaque redaction** to cover private details. Choose **Send** or press **Ctrl + Enter** to send the edited image. **Esc** closes it. To make **Ctrl + Alt + U** use this workflow, enable **Settings → Upload → Preview before Capture and share**. **Capture and share immediately** remains available in the tray or as an assignable shortcut.

### Copying, sharing and combining from history

Open **Tray → Recent captures → Capture history**. Select one capture and choose **Copy image**, **Open in editor** or **Share**. **Share** asks you to confirm the selected host. For a capture with a known upload link, **Copy link** reuses it and keeps the history window open. Files modified or replaced since uploading need a fresh share. Links recorded in 4.10 and earlier are still available under **Recent uploads**.

To combine images, select 2–16 captures with **Ctrl** or **Shift**, then choose **Combine captures**. Choose a vertical strip, horizontal strip or a grid, and use **Move up** or **Move down** to reorder. The result opens in the editor at the original pixel dimensions. Empty space is white. Press **Ctrl + S** to save it or **Ctrl + C** to copy it. Reduce the number of images if the output and its largest source exceed the editor memory limit.

## Update Vyriz

Use **Tools → Maintenance → Check for updates** from the tray or **Settings → Updates → Check now**. If a newer version is available, read its release notes and select **Download and restart**. The progress bar covers the files Vyriz needs. Vyriz waits for active edits, captures, recordings and saves to finish before restarting.

**Settings → Updates** controls the startup check, automatic download and installation, and the **What’s new** window after restart. Startup checking and post-update notes are on by default. Automatic installation is off. The portable folder needs to be writable. Updates use the version manifest on GitHub and preserve your settings, projects and captures.

Install 4.5 once from the ZIP if you are using 4.4 or earlier. Updates after that can be installed from the app.

## Capture modes

| Default shortcut | What it captures |
| --- | --- |
| **Print Screen** | Open the editor over the desktop. Draw with the left button, then right-drag and release to capture. Press **Enter** or choose **Done** to export the current canvas or crop. |
| **Ctrl + Print Screen** | Left-drag a region and release to capture it immediately. |
| **Shift + Print Screen** | Left-drag a region, edit it, then press **Enter** or choose **Done**. |
| **Alt + Print Screen** | Capture the visible bounds of the active window. |
| **Ctrl + Shift + Print Screen** | Capture the virtual desktop across all displays. |
| **Ctrl + Alt + Print Screen** | Start or finish a scrolling capture. |

For an elevated PowerShell or another administrator window, right-click Vyriz in the tray and select **Tools → Maintenance → Print Screen for admin windows…** (under **All commands** in compact mode). Approve the Windows prompt once per session. A separate elevated helper relays plain Print Screen to Vyriz. Bind the key to a region mode first. You can turn the helper off from the same menu. It exits with Vyriz. Secure desktop prompts and protected content are excluded.

If Windows misses a registered **Print Screen** region shortcut, Vyriz also checks the keyboard event for this key. There is no continuous polling or typing history. If Windows opens Snipping Tool instead, turn off the Print Screen shortcut under **Settings → Accessibility → Keyboard** (Ease of Access in Windows 10), then restart Vyriz. You can also assign a different shortcut in Vyriz.

The tray menu also offers **Window under pointer** to outline a window before you click, **Monitor under pointer** to capture a single display, and **Repeat last region** to capture new pixels from the previous coordinates in the current session. The window modes capture what is visible in the window bounds. Move other windows out of the way before capturing.

Press **Esc** to cancel and **Tab** to hide or reveal the editor toolbar. The selection frame shows its pixel dimensions. In **Settings → Advanced**, enable the selection magnifier, include the cursor in still captures, or set a delay of 2, 5 or 10 seconds. Cancel a pending capture from the tray menu. For delayed active-window capture, Vyriz uses the window that was active when you pressed the shortcut.

### Capture a highlighted window or control

Press **Print Screen**, move over a window and right-click once when it is highlighted. The screenshot uses the selected bounds. You can still right-drag any area when right-drag capture is enabled. Capture also works while the Vyriz settings window is open.

In **Settings → Highlight**, toggle the feature, include native Windows controls, and choose the outline and fill colors and their separate opacity values. The dashed outline and tint are preview guides. They stay out of the screenshot. Apps that draw their own interface, such as web browsers, can be captured as whole windows when their contents are unavailable as native controls.

### Hotkeys and profiles

Enter multiple shortcuts separated by commas, for example `Ctrl+F9, Ctrl+Shift+F9`. Leave a field blank to disable its shortcut. The capture mode remains in the tray menu. The six default modes are configured under **Capture**. The three additional modes are under **Advanced**.

Open **Settings → Advanced → Capture profiles** to configure **Chat (@2)**, **Documents (@3)** or **Work (@4)**. Each has a name, clipboard and file actions, a folder, an image format and JPEG quality. Under **Sharing**, choose **Follow upload settings**, **Local only** or **Upload to the selected host**. Enable **Recognize text instead (OCR)** for a capture that opens OCR results in place of normal image output. A blank folder inherits the main folder. Assign a hotkey with **Settings → Hotkeys → Record shortcut**, or enter it manually, for example `Ctrl+F9@4`. An unmarked shortcut uses your main settings.

Hold **Shift** while drawing a capture region to keep it on screen after releasing the mouse button. Use the arrow keys to move it one pixel, **Shift + arrows** to resize, or **F2** to enter width and height. **Enter** confirms and **Esc** returns to region selection.

### Recovering an editor draft

Vyriz keeps up to five local drafts with editable layers under a 128 MiB total budget. Drafts are saved after a short pause in editing or when you close the editor. Choose a draft by time in **Tray → Tools → Images and projects → Recover editor draft** after a crash or restart. **Discard newest editor draft** removes the latest draft. The automatic draft uses up to 48 MiB of canvas and layer data, subject to the editor memory limit. For larger work, use **Save editable project**.

### Scrolling capture

1. Select at least 64 × 64 pixels. Exclude scrollbars, toolbars and sticky headers if possible. Under **Advanced**, enter top or bottom trims in pixels, or enable fixed-edge detection to retry failed alignment with likely sticky content removed.
2. Wait briefly for the first frame. Scroll downward in small steps and let Vyriz match each frame before continuing. The tray tooltip and menu show the accepted frame count and stitched height.
3. Press **F8** to finish or **Esc** to cancel. **F7** removes the last stitched frame and pauses capture. Scroll back to the previous position, then press **F6** to resume. These commands are also available in the tray.

Keep the content still between scroll steps. Vyriz exports the assembled part if it hits the scrolling memory cap. After a display resolution or layout change, start a fresh capture using the new desktop bounds.

## History and quick access

- Open **Recent captures → Capture history** from the tray. Search by name, folder or date (for example **2026-12**). Select a result for a preview, press **Enter** to edit it, or use **Copy image** and **Show in Explorer**. **Add to favorites** saves the selected path, and **Favorites only** filters the list. History scans your capture folders and includes up to 256 paths used for **Save image as**. It shows up to 1,500 recent entries plus favorites.
- Use **Tools → Images and projects → Open clipboard image** to edit the clipboard as its own canvas. Assign a hotkey in **Settings → Capture → Record shortcut**. The **Import size** setting applies. **Ctrl + V** in an open editor adds an image as a layer.
- Use **Tools → Images and projects → Drop an image** to open an empty drop window. Drop a PNG, JPEG, BMP, TIFF or GIF onto it to open a canvas. Drop a file on an existing canvas to insert it as a movable image layer at the pointer. **Ctrl + Z** undoes the drop.
- Open **Settings → Appearance → Tray commands** to choose up to six actions on the main tray menu. Capture modes and Tools still contain the other commands.

## Annotate images

| Tool | How to use it |
| --- | --- |
| Pen, line, arrow, rectangle, ellipse | Draw with the left mouse button. Pick a color and use **− / +** to change stroke thickness. |
| Text and callout | Click or drag, then enter text and choose size, color, alignment and weight. Plain text supports an optional background and outline. **Clear effects** resets both. |
| Step number | Click each place you want to number. Reorder layers and choose **More actions → Renumber steps in layer order** to update the sequence. |
| Highlight, blur, pixelate, smart eraser | Drag over a region. Thickness adjusts effect strength. The smart eraser fills the region using nearby edge colors. |
| Magnify | Drag a rectangle to magnify pixels within it in the image. |
| Opaque redaction | Draw a solid black region over sensitive information. Share the flattened PNG when you need the covered pixels removed from the exported image. Editable projects include the original pixels. |
| Crop | Draw the new output bounds. The crop stays editable until the image is exported. |
| Insert image | Choose a local image, then click to place it at a fitting size or drag to specify dimensions. Hold **Shift** while dragging to keep proportions. |
| Paste image | Press **Ctrl + V** to insert a clipboard bitmap as a layer centered in the output area. |

Select **More actions** (**F10**) → **Annotation style** to use **Default**, **Instructions**, or **High contrast** for new annotations.

### Select, edit and organize layers

Press **S** or pick **Select**, then click an element. Drag it to move. Drag a corner to resize and hold **Shift** to preserve the proportions. The arrow keys move the selection one pixel. Hold **Shift** with an arrow key to move ten pixels. If snapping is enabled, moving objects align to the canvas and nearby layers. Hold **Alt** while dragging to suspend snapping.

Use **Shift-click** or **Ctrl-click** to add or remove layers from a selection and drag or nudge them together. **Ctrl + D** duplicates the selection. **Delete** removes it. **Ctrl + Z** undoes a change and **Ctrl + Y** redoes it. Double-click an unlocked text element or select it and press **F2** to edit it. Changing a selected shape’s color or thickness uses the toolbar controls.

**More actions → Layers** lists the elements. Each layer has commands to select, show or hide, and lock or unlock it. Locked layers are excluded from direct selection on the canvas. Select one layer and use **Move layer up / down** to change which elements draw on top. For an inserted picture, **Image transform** offers horizontal or vertical flip, both 90° directions, and a typed angle.

### Save and reopen editable work

Choose **More actions → Save editable project** to write a `.vyriz` file with the original canvas, crop and layers. Choose **Tools → Images and projects → Open editable project** in the tray to resume editing. Use **Save image** to export a flattened picture. For projects larger than the window, zoom out or scroll to reach the rest of the canvas. The full canvas is retained for export.

## Export and reuse

- **Done / Enter** applies the current profile’s clipboard and file settings. For explicit output without leaving the editor, use **Ctrl + C** to copy, **Ctrl + S** to save to the configured folder, and **Ctrl + Shift + S** to choose a file name, folder and format.
- **Settings → Image** offers lossless **PNG**, **BMP** and **TIFF**, plus **JPEG** quality 1–100. PNG preserves the original pixels at 100% scale. JPEG quality 100 uses the highest JPEG setting and still compresses with loss.
- **Advanced → Export scale** accepts 1–100%, including 50% or 75%. Set an explicit width to override the percentage. Aspect ratio is preserved. The same resulting dimensions are used for automatic file export and image copying.
- **Advanced → Filename template** accepts `{date}`, `{time}`, `{window}` for the current window title, and `{counter}` for the current session’s export number. For example, `Guide_{date}_{counter}`. Existing files are kept with numbered suffixes.
- **Recent captures** lists recent files from the output folders and files saved during the current session. Open one, copy it, or reveal it in Explorer. Choose **Open screenshots folder** to browse the main folder directly.
- **More actions → Pin above other windows** displays the current image above the desktop. Drag it by the image and close it with **Esc** or right-click.
- **Tools → Images and projects → Compare images** in the tray lets you choose two local images. Vyriz compares RGB pixels at matching coordinates, reports the changed count, and highlights changes in pink. You can save a lossless difference image and view it in a pinned window.

### Reopen, organize and reuse captures

- In the tray, select **Edit last capture** to reopen the latest capture. You can assign it a shortcut in **Settings → Capture → Record shortcut**.
- In **Settings → Advanced**, turn on **Keep the last unsaved capture in memory** to reopen a capture you only copied or did not export. Vyriz retains one image until the next capture or exit. The cache uses up to 64 MiB, or the layer and undo memory limit if it is lower.
- In **Advanced**, choose monthly folders such as **2026-12**, nested year/month folders, or no date subfolder. New settings use monthly folders and the **`{app}_{random}`** filename template for names such as **`chrome_K4w7FmS2.png`**. **Save image as** uses the path you choose.
- In **Recent captures**, expand a filename and choose **Copy path** or **Copy filename** to paste text. Choose **Copy file** to paste the file into Explorer, or **Copy image** to paste the pixels into an editor.
- The capture toolbar shows the active profile and its output, for example **Profile 1 · Clipboard + PNG**. If you set a capture delay, a countdown appears near the top-right of the current monitor. Use **Cancel delayed capture** in the tray to stop it.

### Recognize text locally

Press **Ctrl + Alt + T** or choose **Recognize text (OCR)** in the tray. Left-drag a region and release. In the editor, **More actions → Recognize text (OCR)** reads the current canvas or its crop. Change the hotkey in **Settings → Capture → Record shortcut**.

- Review or edit the result. **Join lines** combines it into a paragraph. **Copy text** copies the current contents of the edit field.
- Choose **Automatic (Windows)** or an installed OCR language. **Recognize again** re-runs OCR on the same frozen image. Vyriz remembers the language after successful recognition.
- In Windows 10, use **Settings → Time & Language → Language** to install OCR language components. Windows supplies the available OCR languages.

### Review sensitive data

Choose **Review sensitive data** in the OCR window or editor. You can also choose **Tools → Text and search → Review sensitive data from region** in the tray. Vyriz suggests likely email addresses, phone numbers, and IPv4 addresses. Select a row to locate it in the preview and check each item to cover. Review the full image for text OCR may have missed. The editor's **Opaque redaction** tool can cover regions manually.

Use **Copy redacted image** or **Save redacted PNG** to share a flattened copy with the checked areas covered. OCR uses local Windows components. Vyriz removes the temporary image and result files after recognition.

[Microsoft’s Windows OCR language instructions](https://learn.microsoft.com/en-us/windows/powertoys/text-extractor#supported-languages)

## Settings layout and fonts

Use the sidebar to switch between **Capture**, **Hotkeys**, **Image**, **Appearance**, **Fonts** and **Highlight**. The **Fonts** page has separate choices for the settings window, tray menu, editor toolbar and annotations. Choose an installed family or a **TTF / OTF** file. The settings window previews its font immediately. Click **Save** to apply it and use the tray font the next time you open the menu. **Reset interface fonts** restores the settings and tray defaults.

**Apply** in **Toolbar buttons** or **Advanced settings** saves that section immediately. Cancelling the parent dialog keeps the applied changes. Other edits in the main window still use **Save** or autosave.

In **Settings → Appearance → Color palette**, choose from 20 presets. **Black and white** uses a black surface and white accent. **Minimal** and **Minimal Dark** are neutral alternatives. The collection also includes adaptations of Dracula, Nord, Tokyo Night, Catppuccin, GitHub and Solarized. Selection previews immediately. Use **Accent** or **Panel color** to adjust it, and **Save** to apply it.

## Appearance, memory and portable settings

**Settings → Appearance** controls theme, panel and accent colors, the default pen and thickness, and independent fonts for the toolbar and annotations. Choose an installed font or a local **TTF / OTF** file you can use on Windows. Keep the file at the chosen path. The default is the Windows Segoe UI font. **Advanced** controls toolbar button size and position. **Toolbar buttons** shows, hides and reorders the tools. More actions, Done and Close stay available.

**Settings → Image → Import size** sets a proportional limit of 2, 4, 8, 16 or 32 MP, or **Original if it fits**. A 32-bit pixel buffer needs about 4 bytes per pixel. At 8 MP that is about 32 MB. Vyriz caps a single decoded buffer at 192 MiB. **Advanced → Layer / undo memory** limits inserted images and retained undo history to 16–192 MiB, with 96 MiB by default. Raise that limit for large layers if memory allows. When the undo budget is reached, older changes are discarded. For routine captures on a 2 GB PC, the default PNG and import limit are good starting points.

Settings live at `%LOCALAPPDATA%\Kadr\settings.ini`. **Tools → Maintenance** in the tray exports and imports them as a local INI file. That file records paths, so update folder or custom font paths after moving it to another computer. Choose **Save local diagnostic report** to save the version, architecture, display sizes, capture mode, output format and save status as a text file. Review or share it manually if needed.

If settings or an image format fail, verify the save folder is writable and check free disk space. If a display change interrupts capture, press the shortcut again. If OCR cannot start, check the Windows OCR language features and whether local policy allows Windows PowerShell.

## Zoom and open an image

Choose **Tools → Images and projects → Open image** from the tray to edit a PNG, JPEG, BMP or TIFF. It opens in a resizable window and starts fitted to the available space. Editable projects use the same window. Save a new image with **Ctrl + S** or choose the filename and format with **Ctrl + Shift + S**. Use **Save editable project** to keep the layers. The window title identifies images reduced to fit the decoding budget.

- **Ctrl + wheel** zooms toward the pointer. **Ctrl + +** and **Ctrl + −** zoom from the center.
- **Ctrl + 0** restores 100%. **Ctrl + F** fits the canvas. Both are also in **More actions → View**.
- **Space + left-drag** or **middle-drag** pans. The wheel scrolls vertically and **Shift + wheel** scrolls horizontally. File and project windows have scrollbars.
- Zoom and panning affect the view. Annotations, crop coordinates and export use the canvas pixels.

### Colors, pixel grid and original preview

- Press **I** or open **More actions → Colors → Pick color from canvas**. Click a pixel to sample the color or press **Esc** to cancel.
- **More actions → Colors → Edit HEX color** accepts a six-digit RGB value such as **#00A5FF**. The chosen color applies to the selected annotation if it can be recolored, or becomes the pen color. **Recent colors** keeps up to eight colors until Vyriz exits.
- Use **Ctrl + G** or **More actions → View → Pixel grid**. Zoom to **600%** or higher to see the boundaries between pixels.
- Hold **O** to preview the original pixels, then release it to see your edits. **View → Show original** keeps the preview visible until you select it again or press **Esc**. Copying or saving still exports the edited image.

## Exact and saved regions

1. Choose **Capture modes → Exact region** from the tray and enter the top-left **X/Y**, width and height in screen pixels. Coordinates can be negative on a display to the left of or above the primary display.
2. Use custom dimensions or a size preset. Square and 16:9 derive the height from the entered width. Choose a save slot and name to reuse the region.
3. Apply to preview the outline. **Arrow keys** move it by one pixel and **Shift + arrow** moves it by ten. **Enter** captures and **Esc** cancels.

You can save three named regions and assign each a hotkey and output profile. A saved region captures immediately on the same display layout. After a change to the layout, Vyriz prompts you to verify the coordinates and preview the region. Use **Exact region** to overwrite a slot.

## Record a shortcut

Open **Settings → Capture → Record shortcut**. Pick the action, focus the **Shortcut** field and press the combination. Choose a capture profile and decide whether to append the binding or replace the action's list. Choose **Apply**, then **Save** in Settings. Vyriz checks for duplicates and shortcuts that Windows reserves or another application owns. The comma-separated fields remain available.

## Screen recording

Press **Ctrl + Alt + R** or choose **Record screen** from the tray. Pick a region, the monitor under the pointer at confirmation, or the whole desktop. For a region, left-drag and release. The icon tooltip shows the elapsed time. Press the shortcut again or select **Stop recording** to finalize the file. Use **Recent captures → Show last video in Explorer** to find it.

**Tools → Screen recording → Recording settings** in the tray saves defaults. The start dialog also offers a one-time override. Set a maximum width and height, using **0** on an axis to remove that limit. Vyriz fits the capture within the requested dimensions, preserves its proportions, and rounds to even dimensions. The FPS range is 1–60. Set a duration limit, include the pointer and choose a destination folder. By default, videos go to the screenshots folder. **Advanced → Recording hotkey** changes the start and stop shortcut.

- **Low load** starts with MPEG-4 in MP4, up to 854 × 480, 10 FPS, 1,600 kb/s and one encoder thread. For an older CPU, a tightly selected region also reduces the work required to read the desktop.
- **Standard** uses up to 1280 × 720 and 24 FPS. MPEG-4 and H.264 use the bitrate field. Motion JPEG uses its quality field, where 2 is highest and 31 is smallest.
- **Motion JPEG (MOV)** compresses each frame separately. Files can be large. **H.264 software** and **H.264 hardware** use Windows Media Foundation. Hardware encoding requires a compatible driver and encoder. The MPEG-4 and Motion JPEG options work without a dedicated graphics card.
- **Audio input** lists DirectShow capture devices. Pick a microphone or Stereo Mix if your Windows audio driver exposes it. Choose **Off** for silent recording. One audio input is recorded at a time.

The ZIP includes the recorder for each architecture. Keep the matching recorder executable next to Vyriz. If the display configuration changes, Vyriz stops recording and finalizes the video. When the encoder reports a failure, Vyriz shows the log path and keeps a partial file when it has captured data.

### Capture status and editing during a display change

**Tools → Maintenance → Capture status** in the tray reports clipboard and file results separately. It shows the latest saved screenshot and any files still in the queue. If a file cannot be saved, **Save queue** lets you choose another folder and retry. **Recent captures → Show last screenshot in Explorer** selects the newest file saved in the current session.

During a display change, an editor with annotations or an already selected editing region moves into a normal window. The original canvas, layers and history remain available. Use the scrollbars to reach edges outside the window. An unfinished capture selection can be restarted on the new display layout.

## Profiles, pinning and annotation templates

Open **Settings → Advanced → Capture profiles** and enter executable names such as `chrome.exe, firefox.exe` under **Applications**. Vyriz selects the first matching profile in @2–@4 order for ordinary captures. A shortcut with an explicit profile takes priority. Application matching uses local output or OCR. Use a sharing command to publish deliberately.

**Tools → Images and projects → Capture and pin** keeps a selected region on top. Drag it to move, roll the wheel to zoom, and hold **Shift** while rolling to change opacity. The right-click menu lets the window pass clicks through. Use **Tools → Images and projects → Restore interaction with pinned images** to recover mouse control.

**Tools → Images and projects → Compare with slider** opens the first image on the left and the second on the right. Drag the divider or use the arrow keys. **Compare images** still highlights changed pixels for export. In the editor, use **More actions → Annotation style** to save or apply one of three template slots. Save from a selected annotation to reuse its tool, color, thickness and any text formatting. Step numbers still count automatically on each canvas.

## Batch export and bug reports

In **Capture history**, select up to 16 captures. **Batch export** writes separate copies to a chosen folder. Set the format and maximum width, or use 0 for original size. Vyriz processes files one at a time within the memory limit and reports how many it exported.

**Build bug report** asks for a title, steps to reproduce, expected and actual results, and captions. Vyriz creates a local folder with `report.md` and copies of the selected screenshots. Preview the Markdown locally. To post on GitHub, paste the report and attach the images in the issue so they are accessible there.

## Upload queue and video tools

**Tools → Sharing → Upload queue** lists queued, active, failed and recent successful uploads. Pick a failed item to retry with BasePic or Kappa, or pick a successful upload to copy its link. Up to eight failures can be retried during the current session.

While recording, press **Ctrl + Alt + M** or choose **Add recording marker** from the tray. If the shortcut is occupied, use the tray or assign your own under **Record shortcut**. Vyriz writes the times next to the video in a `.markers.txt` file. **Tools → Screen recording → Go to last recording marker** opens the latest list.

**Tools → Screen recording → Trim recording** accepts MP4 and MOV. Enter start and end in seconds, with up to three decimal digits. Leave the end blank to keep the rest. Fast trimming copies streams and may start at an earlier keyframe. Precise trimming decodes the codecs used by Vyriz recordings and re-encodes the video and audio. Both create a new file, and neither modifies the source.

## Search text and clean up capture history

Open **Tray → Recent captures → Capture history**. Select up to 16 captures and click **Index text**. Vyriz recognizes them one at a time using the configured Windows OCR language. **Cancel OCR** stops the batch and retains completed entries. Type a word or phrase in the history search box to match recognized text alongside filenames, paths and dates. The local index remains available after restart and stores up to 1,000 entries with up to 2,048 characters each. Re-index a modified screenshot to search its latest text. **Clear text index** removes recognized text for all indexed captures.

**Recycle selected** reviews the selected files. **Clean visible captures** reviews the capture list after applying your current search and filters. Both commands skip favorites and show the exact file paths and total size before asking you to confirm. Use **Open Recycle Bin** to restore files. Recycled captures are removed from the local text index. To find a restored image by its contents, index it again.

## Recording test, deferred uploads and window-bound regions

- **Test recording.** Open **Tray → Tools → Screen recording → Test recording (10 seconds)** and select the area you want to record. Move or scroll as you would in a real recording. The results show the measured and configured FPS, estimated missing frames and drops reported by the encoder. If offered, apply the lighter profile and retest. Click **Copy results** to copy the actual output resolution, encoder, FPS and frame counts. The test discards the temporary video.
- **Upload later.** Use **Tray → Tools → Sharing → Capture to upload later** to store a screenshot locally, even with automatic uploads enabled. In **Tools → Sharing → Upload queue** or **Settings → Upload → Upload queue**, select a saved item and choose **Send** or **Remove from queue**. Confirm the host when you send it. You can also select a failed upload and choose **Save for later**. The local queue survives a restart and holds eight images of up to 32 MiB each. If a saved upload fails, it returns to the deferred queue.
- **Follow a window.** Activate the target window, then open **Capture modes → Bind region to active window**. Draw a region inside the window, choose one of the three saved slots and optionally name it. To reuse it, activate a window from the same application and run the saved region command from the tray or its assigned hotkey. Vyriz uses the same relative position and size inside the window after it moves or resizes. If part of the region falls outside active displays or in a gap between them, move the window and try again. The saved slot remains available.
- **Filter history.** In **Capture history**, choose an application and a period. These filters combine with favorites, filename and OCR text search. Older captures with the standard filename format may already show an app. For other older files, use **Unknown application**. Date filters use the file's last-modified date.
- **Settings help.** Select **?** next to a setting for an explanation of how to use it and what it affects. Look for it in Capture, Image, Appearance, Highlight, Upload, Displays and Advanced.

When a shortcut conflicts, Vyriz names the commands or reports that Windows could not register the key. Settings select the affected field. Shortcuts edited through **Record shortcut** open with the affected command selected.

## Lightweight capture, direct OCR, and recording history

- Open **Tray → Capture modes → Lightweight region**, then drag with the left mouse button. Vyriz shows an outline over your live desktop and reads only the selected pixels after release. Press **Esc** or right-click to cancel. Use **Region with editor** when you need a frozen frame and annotation tools.
- Open **Tray → Tools → Text and search → Copy text from region (OCR)** and drag over the text. Vyriz uses the language selected in the standard OCR window and copies the result when recognition finishes. If another app changes the clipboard in the meantime, Vyriz keeps the newer clipboard contents. Use **Settings → Hotkeys → Record shortcut** to bind either command.
- Open **Tray → Tools → Screen recording → Recording history** to see up to 100 recent recordings. It includes Vyriz recordings in your configured video or screenshots folder and the recordings and trims made since installing this version. Select a row to see file size, duration and resolution when Windows can read them. Use **Open**, **Show in Explorer** or **Trim recording**.
- If a screenshot fails to save, click its notification to choose another folder. You can also open **Save queue** in the tray or in **Settings → Capture**, select the screenshot by filename and review the reason. Vyriz stores up to eight failed saves in a local recovery queue with a 256 MiB disk budget. Open the queue after restarting to recover them. If the recovery drive is also unavailable, Vyriz keeps the image in memory and warns before exit.

Before starting a recording, Vyriz compares free space on the destination drive with a 256 MiB minimum. With a duration limit and a bitrate-based encoder, it also estimates the video and audio size. The estimate adds 10% for overhead and bitrate variation. You can cancel or continue from the warning.

## Long recordings

Open **Tray → Tools → Screen recording → Recording settings → Split recordings** and pick 10, 20 or 30 minutes. The default is **Off**. Vyriz keeps one encoder running and starts the next part at a video keyframe near the chosen interval. Completed parts are separate MP4 or MOV files. A crash can leave the part that was still being written incomplete.

**Recording history** groups the parts into one session. Select the session, then pick a part to open, locate in Explorer or trim. Keep the small `.parts` index beside the videos so Vyriz can identify completed files after an interruption. Recording markers use the elapsed time of the entire session.

While recording, Vyriz periodically checks free space on the destination drive. If it drops below the reserve needed to finish writing, Vyriz asks the encoder to stop normally and shows the reason. A drive that fills suddenly can still leave the current part incomplete.

## Video frames, markers and joining parts

- In **Recording history**, choose a recording or a part and click **Video frame**. Enter a position in seconds, such as `12.500`, and click **Preview frame**. Save the original-size frame as PNG, copy it, or open it in the editor. The preview respects the configured image memory budget. **Play from time** uses Windows media support and depends on the installed codecs.
- Choose **Go to marker** to jump to a recorded timestamp. New segmented recordings store part timings in the `.parts` index. Older segmented sessions can jump to markers when Windows can read their part durations.
- Choose **Join parts** for a single recording session and save to a new MP4 or MOV. Vyriz copies compatible streams at their original quality to a new file. Keep the original parts together and allow room for the joined video. The operation runs in the background.
- During a recording, open the tray menu to see the most recent free-space reading, open the recording folder or open **Current recording parts** once a part is complete.

## Compare capture profiles

Open **Settings → Advanced → Capture profiles → Compare profiles**. Choose any two profiles, including the main one, to see changes in the folder, format, quality, clipboard, sharing, OCR and application rules. You can compare edits before applying them. Application-matched profiles still follow the local-only behavior of automatic matching.

## Copy a table with OCR

Capture the table with **Recognize text (OCR)** and choose **Extract table** in the result window. Vyriz estimates rows and columns from word positions. Click a cell, or select a row and column with the keyboard, then correct its text below the grid. **Copy table** copies tab-separated cells for Excel, Google Sheets and other spreadsheets. Use an area with well-separated rows and columns. Text that resembles a spreadsheet formula is copied as literal text.

## Recording pauses and microphone tests

- While recording, press **Ctrl+Alt+P** or use **Pause recording** in the tray. The encoder closes the current part and releases the microphone. Resume with the same shortcut or the tray command. Vyriz continues in the same session, and paused time does not count toward markers or the recording time limit. This also works with regular interval splitting turned off. A recording that you pause is kept as parts. Use **Recording history → Join parts** for a single file. Keep all `.parts` files beside the videos.
- Before recording, choose **Tray → Tools → Screen recording → Test microphone**. Pick a device, speak for three seconds and watch the peak level. Use **Play sample** to listen back or **Try again** to repeat. The sample is stored locally and removed when you close the test.

## Editor and sharing shortcuts

- With the selection tool, **Alt+click** cycles through overlapping visible layers. Use the editor menu to lock the selected layer, unlock it or move it to the front or back of the stack.
- While dragging, the selector shows the size and top-left coordinates in pixels. **Shift+drag** holds the region for adjustment. Use the arrows to move it, **Ctrl+arrows** to adjust its left and top edges and **Shift+arrows** to adjust its right and bottom edges. **F2** opens numeric size and coordinate fields, and **Enter** confirms.
- **Ctrl+Shift+C** or **Copy with frame** copies an image with 24 pixels of padding, a background matching the current theme and a thin outline.
- In the share preview, choose **Check for sensitive data before upload** from the editor menu. Local OCR suggests email addresses, phone numbers and IPv4 addresses. Mark the items you want to cover and choose **Cover selected**. Review the result and send it when ready.

## Editing the structure of OCR tables

Use **Rows and columns** in the OCR table window to insert a blank row above the selection or a column to its left. The same menu deletes the selected row or column. Edit the cells and choose **Copy table** to get the corrected structure.
