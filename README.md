# ucad

A small 2D CAD shell in the spirit of early AutoCAD: a window, a dark editor frame, a pan/zoom grid, a text command line, ASCII DXF model space, and the commands listed below.

The program is C. It does not use a GUI toolkit, FreeType, or a GPU abstraction library. UI text is IBM Plex Sans, licensed under the SIL Open Font License 1.1 (`src/third_party/IBMPlexSans-OFL.txt`), rasterized at startup into a grayscale atlas by the vendored public-domain `stb_truetype`. macOS draws with Metal. Linux and Windows draw with Vulkan, loaded at runtime (`libvulkan.so.1` or `vulkan-1.dll`) so the executable does not link the loader. Both backends speak one C API and upload the same quad, line, and glyph records. Shaders are compiled inside the process: Metal from source, Vulkan from SPIR-V 1.3 built by `src/spirv.c`.

World space is Y-up. The framebuffer is Y-down, origin at the top left. One NDC formula is shared. Metal uses +1 for the Y sign (NDC Y up). Vulkan uses -1 (NDC Y down).

## Build

CMake 3.16+, a C11 compiler, and pthreads.

macOS (Metal, no Vulkan headers):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
./build/ucad --self-test
./build/ucad
./build/ucad drawing.dxf
```

Linux needs the Vulkan headers, X11, and a Vulkan driver. `libXi` is optional and enables smooth scroll. Windows needs the Vulkan headers. The Windows backend is a normal console process so `--self-test` and the startup line stay visible.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/ucad --self-test
```

`--self-test` checks the camera math, scroll conversion, clipping, the font atlas, the job pool, the command parser, line and rectangle commands, snapping, tabs, DXF loading and saving, a tuning file, and the SPIR-V modules. On macOS it also draws one rectangle on an offscreen target and reads it back. On Linux and Windows it loads Vulkan and checks that a device is present. It does not open a window.

The Metal path is the one that has been run: an offscreen pixel test and a live window on an AMD Radeon, with the dark frame, grid, axes, and reference mark. The Vulkan, X11, and Win32 files are written against that same API and have not been executed on this machine.

## Window

The frame is a dark activity bar, document tabs, the drawing, and a status bar. Tabs are numbered from 0 at the left. A tab whose drawing has changed since it was opened or saved ends with `*`. Closing a tab slides the tabs on its right left. The last tab is replaced by a new blank drawing. Typing opens a command field above the status bar. Enter runs the line, Escape clears it. When the command line is closed and no command is running, Enter repeats the last typed command and the arguments that were typed with it. A `line` or `rect` that was placed by clicking starts again at its first prompt. Enter while the line is open runs that line only.

Opening a drawing shows a Style card in a column on the right. The column runs from the top of the window to the status bar. It starts at one fifth of the window, or wider when the card needs the room. The tab strip and the command line stop at its left edge, and the status bar stays the full width of the window. Drag the column's left edge to set the width. That width lasts until the column closes, and the next time it opens it starts from the one-fifth width again. The X at the top right closes the column. Each card has its own X, and removing the last card closes the column. A card that is already open is scrolled into view instead of added again. The wheel over the column scrolls the cards. Over the drawing, the wheel still pans or zooms as before. The Style card lists the linetype scale, a Lineweights row that toggles `$LWDISPLAY`, and each text style. `units` opens a Drawing Units card. Its sections start folded. Each value is shown in a rounded box with a downward arrow, and the arrow opens a list drawn at 95 percent opacity. A prefix of a command shows the rest of the name, the current value in angle brackets, and a colon, in dim light blue. `zoomf` shows `actor <60>: `. Tab accepts that completion and adds a space. The first alphabetical match wins, so `c` completes to `close`, `d` completes to `db`, `n` completes to `new`, `z` completes to `zoom`, `s` completes to `save`, `se` completes to `sens`, and `sn` completes to `snap`. `l` completes to `line`. `la` completes to `layer`, `layd` completes to `laydel`, and `lab` completes to `label`. `lt` completes to `ltype` and `lw` completes to `lweight`. `u` completes to `units`. `-` completes to `-units`.

Commands, with the syntax the prompt accepts. Names are case-insensitive. A bare name prints the current value, except `close`, `db`, `help`, `label`, `layer`, `laydel`, `line`, `new`, `rect`, `rectangle`, `units`, and `-units`. `save` with no path writes the current file when that tab has one. Any other name is `Unknown command`.

- `-units` — set drawing units from the command line, the same prompts as AutoCAD. Linear format is `1` Scientific, `2` Decimal, `3` Engineering, `4` Architectural, or `5` Fractional. The next prompt is the number of digits, `0` to `8`. Angular format is `1` Decimal degrees, `2` Deg/Min/Sec, `3` Grads, `4` Radians, or `5` Surveyor's units, then the number of fractional places, `0` to `8`. The direction for angle 0 is degrees: East `0`, North `90`, West `180`, South `270`. The last prompt is `Measure angles clockwise? [Yes/No]`. Enter keeps the value in brackets. A value outside the range asks the same prompt again. Geometry is not rescaled.
- `close` — close the current tab. Extra words are ignored. An unchanged drawing closes at once. A changed drawing asks `Save changes to <name>? [Yes/No/Cancel] <Y>`. Enter, `y`, or `yes` saves, then closes. An unnamed drawing then asks `Save drawing as:`, and an empty answer there is `*Cancel*`. `n` or `no` closes without saving. `c`, `cancel`, or Escape leaves the tab open. Any other word shows the prompt again. A failed save leaves the drawing open.
- `db` — close the current tab, the same way `close` does.
- `db <n>` — close tab `n`, counting from 0 at the left. A changed tab is shown first and gets the same save prompt. Tabs to its right slide left. A missing tab reports `No tab <n>`. A value that is not a whole number reports `Tab index must be a number`.
- `gain` — print the pan multiplier. `gain <n>` sets it.
- `help` — list every command. Extra words are ignored.
- `label` — attach text to a line. The status asks `Select a line:`, then `Enter label text:`. The text runs along the line, in the line's color, centered, and offset by a small gap. An empty answer is `*Cancel*` and keeps the previous text. Click the text to select it. Drag it along the line or to either side. A drag close to the center, the gap, or the opposite gap snaps there. Escape clears the selection.
- `layer` — open the layer card. `la` is the same command. Extra words are ignored. Each row shows the active mark, the name, an on/off bulb, the color, the linetype, and the lineweight. The linetype and the lineweight are the defaults for objects on that layer. Click either value and pick from the list. The built-in linetypes are Continuous, Dashed, and Dotted, and any pattern already in the drawing is listed too. Lineweights are Default and the standard millimetre widths. A lineweight is drawn only while the Style card's Lineweights row is On. `+` and `−` on the title row add a layer and delete the highlighted one. An empty layer deletes at once. A layer with objects asks `Delete layer "<name>" and its objects? [Yes/No] <N>`.
- `laydel` — delete a layer. `laydel` with no name asks `Enter layer name or [?] <current>:`. `?` lists the names. An unknown name stays in that prompt. Deleting a layer with objects asks the same question as the card.
- `line <x,y> [<x,y> ...]` — draw line segments. `line` with no point starts the prompts. See Drawing below.
- `ltype` — print the current layer's linetype. `ltype <name>` sets that default. `continuous` and `solid` are a solid line. `dashed` and `dash` are a dashed line. `dotted` and `dot` are a dotted line. Any other name must already be in the drawing, or the status is `Unknown linetype <name>`. `linetype` is the same command.
- `lweight` — print the current layer's lineweight. `lweight default` is the 0.25 mm default. `lweight <mm>` sets a standard width, such as `0.25` or `0.50`. Anything else is `Invalid lineweight`.
- `new` — open a tab labeled `untitled`. `save` with no path then reports `No file name`.
- `new <path>` — create that file and open it in a tab. A name with no extension is created as `.dxf`, so `new ~/test` creates `~/test.dxf`. `~` is your home directory. Quote a path that contains spaces. If the file already exists, or the path cannot be created, the status is `Cannot create <path>` and no tab is opened.
- `open` — print the current file name, or `No drawing`.
- `open <path>` — load an ASCII DXF and zoom to the model extents. An unmodified blank tab is replaced. Any other current tab stays open, and the file opens in a new tab. A failed open keeps the previous drawing. At 32 open drawings the status is `Too many drawings`. `~` is your home directory. A name with no extension also tries `.dxf`, so `open ~/test` loads `~/test.dxf`. Quote a path that contains spaces: `open "my drawing.dxf"`.
- `osnap` — print `Osnap off` or `Osnap end,mid,cen` (the modes that are set).
- `osnap <mode>[,<mode>...]` — replace the mode set and turn object snap on. Modes are `end` (`endpoint`), `mid` (`midpoint`), `cen` (`center`), `nod` (`node`), `qua` (`quadrant`), `int` (`intersection`), `per` (`perp`, `perpendicular`), and `nea` (`nearest`). Separate them with commas or spaces: `osnap end,mid,cen`. `osnap on` restores the remembered set. `osnap off` remembers it and turns object snap off. `osnap none` and `osnap non` clear the set.
- `pan` — print the target center. `pan <x> <y>` moves the center there.
- `ppu` — print pixels per world unit. `ppu <n>` sets it.
- `rect <x,y> <x,y>` — draw a closed rectangle. `rectangle <x,y> <x,y>` is the same command.
- `save` — write the current file. With no file name yet, including an `untitled` tab, the status is `No file name`. When the tab has a file name, typing `save` shows that name as `<filename>: ` and Enter writes that file.
- `save <path>` — write an ASCII DXF and name the tab from that path. `~` is your home directory. A name with no extension is written as `.dxf`, so `save ~/test` writes `~/test.dxf`. A failed save keeps the drawing. Quote a path that contains spaces. Entities the writer cannot store stay in the session, and the status says that saving them is not implemented yet.
- `sens` — print zoom per pixel. `sens <n>` sets the precise and trackpad zoom speed.
- `smooth` — print the camera chase time in seconds. `smooth <seconds>` sets it. `smooth 0` snaps.
- `snap` — print `Snap off` or `Snap <spacing>`.
- `snap <spacing>` — turn grid snap on at a positive spacing, measured from the origin. `snap on` restores the last spacing. `snap off` keeps it and turns the grid off.
- `trackpad` — print whether a precise scroll pans or zooms. `trackpad pan` and `trackpad zoom` switch it.
- `units` — open the Drawing Units card. Extra words are ignored. The sections are Length, Angle, Insertion scale, Direction, and Lighting, and each starts folded. Length has Type (Architectural, Decimal, Engineering, Fractional, Scientific) and Precision (`0` through eight places, or the matching fraction). Angle has Type (Decimal Degrees, Deg/Min/Sec, Grads, Radians, Surveyor's Units) and Precision. Insertion scale lists the AutoCAD units from Unitless through US Survey Feet. Direction has Base Angle (East, North, West, South, Custom) and Custom Angle, from `0.0` to `359.9`. Lighting is Generic, Foot-Candles, or Lux. The current value is drawn one point smaller, in the same gray as other card values, inside a rounded outline with a downward arrow. The arrow opens that list over the card at 95 percent opacity. The wheel scrolls a list that is taller than the window. These values are `$LUNITS`, `$LUPREC`, `$AUNITS`, `$AUPREC`, `$INSUNITS`, `$ANGBASE`, and `$LIGHTINGUNITS`. Each tab keeps its own copy, and every object in that tab uses it. Clockwise measure is `$ANGDIR`, set by `-units`. Changing a unit does not rescale the geometry.
- `zoom` — print the target zoom as a percent.
- `zoom <percent>` — set that zoom. 100% is 16 logical pixels per world unit, times the display scale.
- `zoom e` and `zoom extents` — frame the visible model. With nothing visible, that frames the reference rectangle from (0,0) to (10,6).
- `zoomfactor` — print the notch step. `zoomfactor <n>` sets it, from 3 to 100. The default is 60.

While `line` or `rect` is asking for a point, the next word is a pick option rather than one of the commands above:

- `u` or `undo` — drop the last segment of the current `line`.
- `c` or `close` — join the first point of the current `line` and end it.
- `end`, `mid`, `cen`, `nod`, `qua`, `int`, `per`, `nea`, or `non` — a one-shot object snap for the next point. The long names from `osnap` work too. `non` and `none` ignore object snap and the grid for that one point.

`sn` completes to `snap`. `s` completes to `save`. `se` completes to `sens`. `os` completes to `osnap`. `o` completes to `open`. `z` completes to `zoom`. `p` completes to `pan`. `l` completes to `line`. `r` completes to `rect`. `recta` completes to `rectangle`. `sm` completes to `smooth`. `c` completes to `close`. `d` completes to `db`. `n` completes to `new`. `u` completes to `units`. `-` completes to `-units`. During `line`, `u` is still undo.

The mouse wheel zooms about the cursor. One notch multiplies the view by `1 + zoomfactor/100` (1.6× at 60, 2× at 100). A precise trackpad scroll pans, unless Option, Control, or Command is held (those force zoom) or Shift is held (that forces pan). At zoomfactor 60, trackpad zoom matches the previous speed. Other values scale that speed by the ratio of the log steps. A notch that pans moves 80 backing pixels, and that distance does not follow zoomfactor. The middle button pans. Space plus the left button pans. Space does not open the command line. The left button selects an activity icon. During `line` or `rect`, a click in the view enters the snapped point. A typed coordinate stays exact. A left drag is reserved for a later selection tool.

## Drawing

`line` and `rect` add model-space geometry on the current layer. A new drawing starts on layer 0. Color, linetype, and lineweight follow that layer. `l` completes to `line`. `r` completes to `rect`. `rectangle` is the long name of `rect`. The entities stay in the session drawing.

`line` keeps asking for points. The status bar shows `Specify first point:`, then `Specify next point or [Undo]:`, and after two segments `Specify next point or [Close/Undo]:`. `u` or `undo` drops the last segment. `c` or `close` joins the first point and ends the command. A blank entry ends the command once a segment exists. A blank entry at the first prompt resumes from the last point of the previous line, or ends the command when no point has been entered yet. Escape ends the command, keeps every segment already placed, and shows `*Cancel*`.

`rect` asks for two corners and builds a closed four-vertex polyline, in the order AutoCAD uses: first corner, the corner sharing its Y, the opposite corner, then the corner sharing its X. `rect 0,0 10,5` answers both prompts at once. `line 0,0 10,0 @0,5` does the same for a line.

Points are `x,y`. `@dx,dy` is relative to the previous point. `dist<angle` is polar from the origin, and `@dist<angle` is polar from the previous point. Angles are degrees, counterclockwise from +X. A third value in `x,y,z` is accepted and ignored. While either command is running, space acts as Enter, and the cursor draws a white rubber-band of the segment or rectangle that the next point will place. The band follows the snapped point, and a marker shows which snap hit.

## Snapping

`osnap` is object snap. It is on at startup for endpoint, midpoint, and center. It applies to the cursor during `line` and `rect`: the rubber-band and the click use it. A typed `x,y` is not snapped. The aperture is 10 pixels. The closest candidate inside it wins, and a tie prefers endpoint, then midpoint, center, node, quadrant, intersection, perpendicular, and nearest. An object hit beats the grid. Off and frozen layers are not targets. Text is not a target.

`osnap end,mid,cen` replaces the set. Names can be commas or spaces: `end`, `mid`, `cen`, `nod`, `qua`, `int`, `per`, `nea`. `osnap off` remembers the set, and `osnap on` restores it. `osnap none` clears it. `os` completes to `osnap`.

While a point is being picked, a mode name is a one-shot override: `end`, `mid`, `cen`, `nod`, `qua`, `int`, `per`, `nea`, or `non`. `cen` is center, because `c` already closes a line. The status bar asks `Endpoint of`, and the same way for the other modes. A miss keeps the command and reports `No endpoint found.` The next successful click or typed point clears the override. `non` ignores object snap and the grid for that one point.

`snap` is a grid based at the origin, and it is off until set. `snap 0.5` turns it on at that spacing. `snap off` keeps the spacing. It is used when no object snap is inside the aperture. Perpendicular needs a previous point. Tangent, extension, parallel, and insertion are not implemented. There is no function-key toggle; `snap` and `osnap` are the switches.

## DXF

ASCII DXF only. A file that starts with `AutoCAD Binary DXF` is rejected. `./ucad drawing.dxf` loads that file and frames it on the first view.

Model space is what is drawn. Paper-space entities (group 67) and the `*PAPER_SPACE` block are skipped. Geometry in the ENTITIES section is the drawing. If that section has no model geometry, entities stored on the `*MODEL_SPACE` block are used instead. Other blocks appear when an INSERT references them, including scale, rotation, and a rectangular array. Layer 0 inside a block follows the INSERT's layer. Bylayer and byblock colors follow AutoCAD, and a true color (group 420) overrides the ACI color. Off and frozen layers are hidden and are left out of the extents.

Drawn entities are LINE, POINT, CIRCLE, ARC, ELLIPSE, LWPOLYLINE, POLYLINE, TEXT, plain MTEXT, INSERT, SPLINE, HATCH, DIMENSION, LEADER, ATTRIB, XLINE, RAY, SOLID, TRACE, MULTILEADER, MLINE, WIPEOUT, and TOLERANCE. Polyline bulges are arcs, and a nonzero width is the outline of the stroke. The extrusion axis (groups 210, 220, 230) is applied before the geometry is drawn, so an entity flattened along (0,0,-1) is mirrored. Text uses its rotation and the standard alignment points, and `\U+XXXX` is decoded to a character. A text style supplies the fixed height, the width factor, and the oblique angle. The font stays IBM Plex. Linetypes come from the LTYPE table and follow `$LTSCALE`, the layer, and the entity. When `$LWDISPLAY` is on, group 370 and the layer lineweight change the width in pixels. A spline-fit polyline draws the fit vertices and leaves out the spline control frame. `$PDMODE` and `$PDSIZE` choose the point symbol: a positive size is in world units, and a zero or negative size is a fraction of the view. A solid hatch is filled. Other hatch lines come from the families stored on the entity, or from ANSI31 through ANSI38, LINE, NET, and DOTS when the file does not store those families. An MLINE draws each element of its MLINESTYLE. A missing style uses two offsets. A wipeout covers geometry drawn before it. A tolerance is plain text. A dimension or leader that names a block is drawn as that block. An attribute is drawn at its own insertion point. XLINE and RAY are clipped to the view. 3D solids, full MTEXT columns, and other hatch patterns are skipped rather than failing the file. `save` writes an ASCII DXF of the header variables, layers, linetypes, styles, blocks, and model-space entities this program stores. The header includes `$INSUNITS`, `$LUNITS`, `$LUPREC`, `$AUNITS`, `$AUPREC`, `$ANGBASE`, `$ANGDIR`, and `$LIGHTINGUNITS`. A drawing that omits one of those keeps the AutoCAD default: decimal length with four places, decimal degrees, east as angle 0, counterclockwise, generic lighting, and unitless insertion scale. A failed save keeps the drawing. An entity the writer cannot encode stays in the session, and the status says that saving it is not implemented yet. Binary DXF stays unsupported.

An empty drawing still shows the reference rectangle, its diagonal, and the origin axes. A drawing with model geometry hides that rectangle and keeps the axes. The tab title is the file name.

## Input file

Defaults, then `~/.config/ucad/input.conf`, then `./ucad-input.conf`. `#` starts a comment.

```
zoom_per_pixel 0.0025
zoomfactor 60
pan_gain 1
smooth_tau_sec 0.045
min_pixels_per_unit 1e-6
max_pixels_per_unit 1e6
grid_minor_px 12
precise_scroll pan
```

`precise_scroll` is `pan` or `zoom`. `zoomfactor` is an integer or fraction from 3 to 100. A mouse notch zooms by `1 + zoomfactor/100` per line. A trackpad delta is already in points. The display scale turns those points into backing pixels, and zoomfactor then scales the zoom in log space against the 1.6× step of the default. On X11, XInput2 scroll valuators are fractional notches (`precise` stays off), so they take the notch path. Buttons 4 through 7 are the notch fallback.

Set `UCAD_VK_VALIDATION=1` to enable the Khronos validation layer when it is installed.
