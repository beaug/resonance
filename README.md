# Resonance

Resonance is a virtual guitar pedalboard for Linux and Windows. Connect an audio interface, arrange your pedals, choose an amp and save the board for your next song. Switch effects with a MIDI foot controller and send the processed sound to OBS.

- Combine distortion, delay, flanger, phaser and supported Neural Amp Modeler (NAM) captures.
- Tune silently or listen to the clean guitar while tuning.
- Route low-latency audio through PipeWire/JACK on Linux, or **WASAPI** (Shared w/ `IAudioClient3` low-latency or Exclusive) and **ASIO** on Windows. The desktop app uses C++20 and Qt 6 Widgets.

![A saved four-pedal song board running with simulated audio](board-preview.png)

## Run on Windows

Download **Resonance-Windows-x64.zip** from a [release with Windows support](https://github.com/beaug/resonance/releases). Choose **Extract All**, then open **resonance.exe** in the extracted folder. Keep the DLLs and plugin folders beside the EXE. For ASIO, install your interface manufacturer's Windows driver first. Earlier Linux-only releases do not include this ZIP.

## Install on Linux

Choose the installer for your distribution from [GitHub Releases](https://github.com/beaug/resonance/releases). The packages target 64-bit Intel and AMD computers with PipeWire. Source archives are for building the app yourself.

| System | Package to choose | Installation |
| --- | --- | --- |
| Pop!_OS 24.04 or Ubuntu 24.04 | `*-ubuntu24.04.deb` | Open with COSMIC Store or your software installer. |
| Debian 13 | `*-debian13.deb` | Open with your package installer. |
| Fedora 45 | `*.fc45.x86_64.rpm` | Open with Software or use DNF. |
| Arch Linux | `*.pkg.tar.zst` | Open with a graphical pacman frontend or use pacman. Keep the archive intact. |

If your desktop has no local package installer, open a terminal in the download folder and use the command for your distribution. Keep just one matching download there.

```sh
# Pop!_OS or Ubuntu 24.04
sudo apt install ./resonance-pedalboard_*-ubuntu24.04.deb
# Debian 13
sudo apt install ./resonance-pedalboard_*-debian13.deb
# Fedora 45
sudo dnf install ./resonance-pedalboard-*.fc45.x86_64.rpm
# Arch Linux
sudo pacman -U ./resonance-pedalboard-*-x86_64.pkg.tar.zst
```

On Arch, the package uses `pipewire-jack`. If your system uses a standalone JACK server, review any proposed audio stack changes before accepting. See [Building from source](#building-from-source) for native JACK.

Turn your monitoring volume down, open **Resonance** from Applications and choose your audio devices. Playback starts automatically.

For a Scarlett 2i2 4th Gen that needs the direct guitar route, click **Set up Guitar 1** beside **Find input** and confirm. The button also appears after an all-silent input check. Look for **Guitar 1** under **Channel** once the hardware confirms the route. To switch it off, use **••• → Scarlett 2i2 Gen 4 direct input**. This optional setting remembers your choice and routes front input 1 to USB channel 3 while Resonance is open. It affects other apps using that channel. Turning it off or closing Resonance normally restores the previous route. See the Scarlett notes below.

If you used the prototype, your settings and saved boards are shared with the installed app. Choose **••• → Import NAM folder…**, select the old project's **pedals** folder and reselect your board. Existing captures are kept. The installer contains the three built-in amp voices and the pedal effects. Downloaded and personal captures stay out of the installer.

Install a newer package for your distribution to update. To uninstall, remove `resonance-pedalboard` with your system package manager. Your boards and library remain in your home folder.

## Building from source

To build and test a package from a Git checkout on an x86-64 Linux machine with Docker, run `bash packaging/build-in-docker.sh arch`. Replace `arch` with `fedora`, `debian` or `ubuntu` for the other targets. The script exports the current commit, builds as an unprivileged user, runs the tests and installs the package in a second container for a headless launch check. Successful packages appear in `dist/`. The manual **Build Linux installers** GitHub Actions workflow runs all four jobs and keeps their outputs as downloadable artifacts.

### Local Pop!_OS or Ubuntu build

To make a new installer, run `sh package.sh` from the project folder on Pop!_OS 24.04 with the development dependencies below and `dpkg-dev` and `file` installed. CPack writes the installer to `dist/`. The installed app runs the compiled binary directly and requires no build tools.

From the project directory, run `sh run.sh`. It builds the app in `build/` and starts it with `pw-jack`. Run it as your regular desktop user. For a fresh system with PipeWire already running, install missing dependencies with

```sh
sudo apt install build-essential cmake pkg-config qt6-base-dev libsndfile1-dev pipewire-jack pipewire-bin libjack-jackd2-0 python3 alsa-utils
```

For a native JACK session, build with CMake as shown below and launch `./build/resonance` directly.

## Build and run on Windows (WASAPI & ASIO)

### Build a portable ZIP on GitHub

Open [Actions → Build Windows app](https://github.com/beaug/resonance/actions/workflows/windows.yml), choose **Run workflow**, select the branch and run it. Download **Resonance-Windows-x64.zip** from **Artifacts** on the completed run. Pull requests and pushes to `main` also build and test the ZIP.

To publish the Windows download, create a release from a tag that includes the workflow and Windows sources. Publishing the release starts a fresh build of the tagged commit and attaches the ZIP when the launch check passes. This leaves the Linux assets in place. For a release that locks assets on publication, run the workflow on the tag first and attach the downloaded ZIP to the draft before publishing.

The workflow uses MinGW-w64, Qt 6 and libsndfile from MSYS2 UCRT64. To reproduce it locally, put the UCRT64 `bin` directory first on PATH with the packages listed in [windows.yml](.github/workflows/windows.yml) installed. Run `python packaging/build-windows.py` with Windows Python 3.10 or newer. It extracts the ZIP and runs `resonance.exe --check-install` with only Windows system tools on PATH. This checks Qt startup and SVG rendering without opening audio devices.

### Windows audio support

Windows builds support **WASAPI** (Shared mode using `IAudioClient3` low-latency periods when supported, plus optional Exclusive mode), **ASIO** (loaded directly from installed COM drivers under `HKLM\SOFTWARE\ASIO` — no Steinberg SDK download required), **WinMM MIDI** footswitches, and a secondary loopback output for OBS (e.g. VB-Cable or VoiceMeeter).

### Prerequisites

- Visual Studio 2022 (or Build Tools) with the C++ desktop workload
- CMake 3.20+
- Qt 6 (`Widgets`, `Network`) and `libsndfile` (via [vcpkg](https://github.com/microsoft/vcpkg) using the included [vcpkg.json](vcpkg.json), or separate installs)

### Build with vcpkg + MSVC

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE=C:/path/to/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
.\build\Release\resonance.exe
```

If you have Qt 6 installed separately (e.g. via the Qt Online Installer), pass `-DCMAKE_PREFIX_PATH=C:/Qt/6.x.x/msvc2022_64`. To compile against an official Steinberg ASIO SDK instead of the built-in ABI definitions, pass `-DASIO_SDK_DIR=C:/path/to/asiosdk`.

### Windows audio & OBS notes

- **Audio backend selector**: Use the **AUDIO** dropdown to switch between **WASAPI (Shared)**, **WASAPI (Exclusive)**, and **ASIO**. When **ASIO** is selected, click **ASIO panel** to configure your interface's buffer size and sample rate.
- **ASIO duplex requirement**: ASIO requires input and output to use the same driver. WASAPI lets you mix separate input and output devices and resamples automatically if their shared-mode rates differ.
- **Send to OBS**: Windows does not provide a built-in user-mode virtual microphone like PipeWire. Either install a virtual audio cable (such as **VB-Cable** or **VoiceMeeter**), pick its playback side (e.g. `CABLE Input`) in the dropdown beside **Level**, and capture `CABLE Output` in OBS — **or** use OBS's built-in **Application Audio Capture** targeting `Resonance.exe`.
- **Find input** checks the selected device in WASAPI Shared, WASAPI Exclusive or ASIO. Mute the strings for two seconds, then play repeated notes for six seconds. The check shows the number of audio blocks received and each channel's peak. It writes a diagnostic report to `%LOCALAPPDATA%\cache\Resonance\input-check.txt` without saving audio. For the Scarlett 2i2 4th Gen, choose **Focusrite USB ASIO** for both devices and use **Input 1** or **Input 2** for the guitar. The other two channels are loopback.

## Scarlett 2i2 4th Gen

On **Windows**, if Find input receives blocks but every channel stays silent, check **Focusrite Control 2 → … → Preferences → Device → Loopback modes**. In **Audio capture** mode, USB inputs 1 and 2 carry the individual analogue inputs. In **Stream** and **Video call**, they carry the loopback mix and channels 3 and 4 are unused. Check the mix before changing an existing streaming setup. See [Focusrite's 2i2 guide](https://userguides.focusrite.com/hc/en-gb/articles/19640363311890-Using-Focusrite-Control-2-with-your-Scarlett-2i2-4th-Gen).

For an independent Windows check, build `cmake --build build --config Release --target Scarlett-Check`. Close Resonance and run `Scarlett-Check.exe`. It opens only the Focusrite Analogue 1 + 2 endpoint using WinMM and writes the levels to `scarlett-check.txt` beside the executable. It does not play or save audio. If the readings rise while you play, compare them with **Find input** in Resonance.

### Linux direct routing

For USB ID `1235:8219`, the connected interface reported four capture channels and two playback channels in `/proc/asound/Gen/stream0`. Its supported rates include 48 kHz. Resonance preselects the Scarlett 2i2 when it recognises the name at launch. The numbered USB channels can carry mixer outputs instead of the matching front jacks. For a guitar in front input 1, turn down your listening volume, click **Set up Guitar 1** and confirm. Resonance automatically selects **Guitar 1** when the route is ready. The available channels depend on your active sound profile. Confirm the input meter responds to the guitar before engaging the effect.

## First sound

1. Turn the monitor or headphone volume down. Connect the Scarlett, plug the guitar into an instrument input, select **INST** if available and switch direct monitoring off to avoid hearing a second dry signal.
2. Resonance watches for device changes. Choose your interface under **Input device**, then select the guitar jack under **Channel**.
3. Choose **Output device** for your speakers or headphones. Resonance uses the front stereo pair when labelled, otherwise the first two channels or the sole mono channel. Using the same interface for both directions is a good starting point.
4. Audio starts automatically once both devices and the input channel are available. Look for the green dot and **Live**. You can choose a MIDI source at any time. The starter board has both pedals bypassed. A saved board restores its own switch states and levels. Play a note and raise your listening volume gradually. If INPUT reaches red, lower the input fader. If the Scarlett itself clips, reduce its hardware gain.
5. Click the metal switch or press **Space**. Drag the knobs vertically to change drive, tone and effect level. Change devices or channels directly. Resonance reconnects the audio ports for you.

**Master Mute** silences playback and the OBS send together. The input meter, tuner and MIDI stay active. Click **Unmute** to hear the board again. Mute stays in effect through board and device changes. A new session opens unmuted.

Resonance remembers the input device, channel, output device, MIDI footswitch and **Show apps** setting separately from song boards. It waits for missing devices and reconnects when they return. A missing MIDI controller does not prevent guitar playback. Select **Select input** or **Select output** to clear a device and disconnect audio. **Refresh** rechecks devices immediately.

**No guitar handy?** Click **Loop…** and choose a mono or stereo WAV or FLAC up to 60 seconds at the displayed sample rate. Stereo files are averaged to mono. The clip repeats in place of the live input. Choose an output device to hear it. Reselect an input device to return to guitar. Loop files are only selected for this session. If the server changes rate during playback, reload a matching clip.

## Record the pedalboard in OBS

1. Once the green connection indicator appears, click **Send to OBS**. Play a few notes and watch the small meter next to the button.
2. Open OBS normally. In **Sources**, click **+ → Audio Input Capture (PulseAudio)**. Create a source, select **Resonance Guitar** under **Device** and click **OK**. You only need to add this source once per scene.
3. Check that the OBS mixer responds. **Output** sets the volume for both playback and OBS. Leave **Level** beside **Send to OBS** at **0 dB** to match Output, or adjust it to make only the recording louder or quieter. Muting **Output** silences both.

The virtual microphone receives the full pedal chain, including delay tails, or your loop if one is playing. The **Input** fader controls how hard you drive the pedals. The OBS send takes the result after **Output**. To change just your listening volume, use the headphone or monitor knob on your interface. To avoid doubling the guitar, leave monitoring off for this source in OBS and mute any Desktop Audio or Scarlett source that also picks up the guitar.

The send starts off. Resonance remembers the switch and recording level across sessions and board changes. **Master Mute** and **TUNE - BYPASS** silence the send. After you first enable **Send to OBS**, the virtual microphone stays available to OBS and other recording apps until you close Resonance. Switching the send off feeds silence to the same microphone. Switch it back on to resume at the previous recording level without reselecting the source in OBS.

Resonance manages a [PipeWire loopback](https://docs.pipewire.org/page_module_loopback.html) using `pw-loopback` from `pipewire-bin`. This feature needs PipeWire with JACK and PulseAudio compatibility. If the device is missing, check that the switch is on, then reopen the OBS source properties. The meter in Resonance shows the signal being sent. Confirm reception in the OBS mixer.

## Build and save a board

Start from **Starter · Ember + Drift** or click **New** for an empty chain. An empty board passes the guitar through the two global faders. Choose **+ Pedal** to append Ember distortion, Drift delay, Flanger, Phaser or a NAM capture. New pedals start bypassed. Click the metal switch on each pedal to engage it.

The signal flows left to right. Use **+ Amp** to add an amplifier. Use **←** and **→** below a pedal to move it or **×** to remove it. Reordering keeps the knob values, MIDI switch and active state with that pedal. You can add multiple copies, each with its own settings. Scroll horizontally to reach the rest of a long chain. The file format allows 64 pedals. Real-time capacity depends on your CPU and especially on the number and size of NAM captures.

- **Save** (Ctrl+S) names a new board or updates the current saved board. An asterisk indicates changes.
- **Save as…** makes a separate version, for example a song's verse and solo.
- Select a name under **Board** to switch while playing. You can save, discard or cancel if the current board has changes. Resonance reopens the last selected saved board on launch. The board and its gains load before automatic playback starts.
- **••• → Delete saved board…** removes the saved file after confirmation and leaves the current pedals open as a draft.

Board files live in `~/.config/Resonance/boards/` (or under `$XDG_CONFIG_HOME`). They store the order, all knob values, bypass states, MIDI mappings, global input and output levels, and NAM filenames. Keep the corresponding files in `~/.local/share/Resonance/pedals/` when moving or backing up a board. Loading a board with a missing capture leaves the active chain unchanged. Device selections, loop files and delay tails are separate from saved boards. Keep monitor volume low when trying a preset with different levels.

## Choose an amplifier

Click **+ Amp** beside Resonance. Start with **Clean** for headroom, **Crunch** for breakup or **High Gain** for heavier distortion. These are original amp sounds that work offline. The new amp switches on immediately, so start with Output low. Existing boards keep their sound until you add an amp.

![High Gain amp between Ember and Drift](amp-preview.png)

- **Gain** sets how hard the guitar drives the preamp. **Master** adjusts the amp's level into the next pedal.
- **Bass**, **Mid** and **Treble** shape the amp tone. Start at 50 for a flat EQ.
- **Cab** adds a speaker-style treble roll-off. **Power** bypasses the entire amp, including EQ and Cab. You can also assign the amp to a MIDI footswitch.
- Choose **Change amp** or click the model name on the amp to swap sounds while keeping the five knob settings. The amp starts before the first delay, or at the end if there is no delay. Use the arrows to move it and **×** to remove it.

For a captured amp, choose **+ Amp → NAM amp…**. Pick a public model from the [NAM_models collection](https://github.com/pelennor2170/NAM_models), reuse a saved capture or choose **Import .nam…**. The same model compatibility and sample rate limits as the NAM pedal library apply. Gain adjusts the signal entering the capture. EQ and Master shape the result. Cab starts off when switching to NAM. Turn it on for direct amp captures and leave it off if the capture already includes a cabinet.

Use **Save** or **Save as…** to remember the model, position, controls, Cab, Power and MIDI mapping with your board. Keep any referenced NAM files in `~/.local/share/Resonance/pedals/`. There is one amp slot per board, separate from the NAM pedal slots.

## Flanger and Phaser

**Flanger** blends the original signal with a short, sweeping delay and feedback. **Phaser** runs the signal through six all-pass stages and mixes it with the dry sound for moving frequency notches. For both effects, **Rate** sets sweep speed from 0.05 to 5 Hz, **Depth** sets sweep range, and **Mix** sets the processed proportion. Try 50% mix to hear the strongest cancellation. Move the effect before Ember for a different sound, or after Ember and before Drift so the delay repeats the sweep.

## Guitar tuner

Select a live guitar input and click **TUNE - BYPASS**. You can tune while playing, while muted or with only an input connected. Each tuning session starts silent. The tuner uses the clean signal before the global fader and effects. Audio loops are excluded. Turn off hardware direct monitoring if you want complete silence.

Click **Hear guitar** to hear clean notes through the selected output. Master Mute also silences these notes. The global Input and Output faders still apply. All pedals stay bypassed. Click again to mute. If the button is disabled, leave the tuner and select an output device first.

The **Send to OBS** microphone stays silent throughout tuning. If OBS also captures your desktop or the Scarlett directly, those separate sources may still pick up your guitar.

Choose a tuning from the dropdown in the top left. Resonance remembers your last choice. The buttons show the open strings from low to high.

| Tuning | 6 | 5 | 4 | 3 | 2 | 1 |
| --- | --- | --- | --- | --- | --- | --- |
| Standard | E2 | A2 | D3 | G3 | B3 | E4 |
| E Flat | E♭2 | A♭2 | D♭3 | G♭3 | B♭3 | E♭4 |
| Drop D | D2 | A2 | D3 | G3 | B3 | E4 |
| Drop C | C2 | G2 | C3 | F3 | A3 | D4 |
| Open C | C2 | G2 | C3 | G3 | C4 | E4 |

Pluck one string at a time. The tuner highlights the nearest target and shows which way to tune. For a big change, click a note to lock the target. For example, choose **Drop C** and click **C2** before lowering the thickest string from E. Click the same note again for automatic detection. If the pitch is more than 250 cents from every target, the tuner asks you to pick a string.

Choose **Chromatic** to tune to any note. The tuner uses A4 = 440 Hz and turns green within ±3 cents.

Click **TUNE - BYPASS** again to return to your board. Resonance clears pending repeats and ignores MIDI pedal presses while tuning. The selected pedals, their settings and switch states stay intact.

![Chromatic tuner showing an A2 that is 17.4 cents flat](tuner-preview.png)

## Signal chain and global levels

**Guitar or loop → Input gain → Pedals and optional amp, left to right → Output volume**

The two global faders beside the meters work while playing and when the pedals are bypassed. Both start at **0 dB** (unchanged level), remember their settings across launches and leave all pedal controls untouched. Double-click a fader to return to 0 dB or drag it to the bottom to mute.

- **Input** (−60 to +24 dB) sets the level feeding the chain. Boosting it can drive the distortion or NAM capture harder. This is software gain and leaves the Scarlett’s hardware settings alone. Existing echoes can still ring out when you mute the input.
- **Output** (−60 to +12 dB) adjusts the final volume for playback and the OBS send, including delay repeats, without changing the distortion. Use this to turn down the whole rig.

Each peak meter reads the level after its fader, before clipping at 0 dBFS. Lower the corresponding fader if it reaches red. **Find input** reads raw capture levels independently of these controls.

Click each metal switch independently. **Space** toggles the first Ember or NAM pedal, **D** the first Drift, **F** the first Flanger and **P** the first Phaser.

## Drift delay

Place Drift after distortion to repeat the distorted guitar, or use it alone for clean echoes. Bypassing Drift fades out the repeats over 5 ms and discards the old delay line.

- **Time** sets the spacing between echoes from 20 to 1,020 ms. The default is 360 ms. Changing the time crossfades between delay taps.
- **Feedback** sets how much of each repeat feeds the next, up to 90%. Turn it down to zero for a single echo.
- **Mix** adds repeats to the original signal. Start at 35% and raise it for a louder echo.

## NAM pedal library

1. Click **NAM library…** to replace the first Ember or NAM pedal, or use **+ Pedal → NAM capture…** to append a separate pedal. Saved captures are listed first. Type part of the name to search, or select **Full catalog** for all root-level .nam files from the public [NAM_models repository](https://github.com/pelennor2170/NAM_models). The starter list focuses on pedals. The full catalog also contains amps.
2. Select **Load pedal** on a saved item, **Download & load** for a public capture, or **Import .nam…** for a local file. Extract ZIP archives first. No account is required for this GitHub library.
3. Toggle the pedal with the footswitch or the learned MIDI control. **Input** changes the signal level entering the capture (50 is unity), **Tone** adjusts the treble roll-off and **Level** sets the output relative to an automatic reference trim. Start with low monitor volume. Captures can vary in loudness.
4. Click **Use Ember** to convert the first NAM pedal back to Ember. All captures in the chain must share the server sample rate.

Captures are validated before they are cached in `~/.local/share/Resonance/pedals/` (or under `$XDG_DATA_HOME`) for offline use. If GitHub is unavailable or the catalog is rate-limited, saved models and local import still work.

The native inference engine handles classic mono, ungated Tanh WaveNet and mono LSTM configurations. It does not support all NAM variants, additional output heads or arbitrary activation functions. Limits are 4 MiB per file, 60,000 weights and 32 channels per hidden layer. Use a Feather or Lite capture first on slower machines. The JACK rate must match the model. Files without a declared sample rate are treated as 48 kHz. No NAM plugin or external host is needed for supported models.

## Ember metal distortion

Start with **Drive 84, Tone 65, Level 50**. Drive adds saturation, Tone adjusts the treble roll-off, and Level controls the processed volume. The default level was matched to a low A test tone peaking at −32.5 dBFS. Chords and sustained notes can sound louder, so start with the monitor volume down. Lower Tone toward 45 for less fizz or raise it toward 80 for extra pick attack.

Ember cuts excess bass before 4× oversampled clipping, scoops the mids around 750 Hz and rolls off high frequencies to approximate a cabinet. A gate follows the clean input to reduce noise between riffs. Bypass passes the dry guitar signal through without the gate.

## Find the guitar input

Select the Scarlett under **Input device** and click **Find input**. Playback and the OBS send pause during the check. Mute the strings for two seconds, then play repeated notes for six seconds when prompted. The check opens only capture ports on the selected device. Each meter shows the live level, then holds the peak from the playing interval.

Resonance selects a channel only if it rises clearly above the quiet level for several intervals and its peak is more than twice as high as every other channel's. If the result is ambiguous, the selection stays unchanged. Close the dialog to resume automatically. Cancelling keeps the previous selection. The check writes port names, meter readings and a summary to `~/.cache/Resonance/input-check.txt`. It saves no audio. A new check replaces the previous report.

- If all inputs stay silent on the Scarlett 2i2 4th Gen, use **Set up Guitar 1** for front input 1. If the button is unavailable or the route is already active, check the selected capture device and input mute in your desktop sound settings. Try the interface's Pro Audio profile if available, then refresh.
- If several channels track the guitar together, stop other audio sources and repeat the check. A mixed source can hide which physical jack is in use.
- If both **INPUT** and **OUTPUT** move during normal playback but you hear nothing, check the output device, its mute and volume, and the headphone or monitor connection. The meters show software levels before hardware playback.

### Scarlett 2i2 Gen 4 troubleshooting

If **Set up Guitar 1** and the desktop checks above do not restore audio, the source tree includes an optional diagnostic. Close Resonance and any apps using the interface, then run `./check-scarlett.py` from the project directory. This requires Python 3, `alsa-utils` and `pulseaudio-utils`. The script checks the Scarlett's current mixer routes and desktop source volume and mute. It compares direct four-channel USB capture with desktop capture through PipeWire's PulseAudio service. Mute the strings between tests and play repeated notes at each **PLAY NOW** prompt.

The script saves levels and routing details to `build/scarlett-check.txt`. No audio is saved and it makes no mixer changes. A busy USB device means the direct check could not run. If the USB check shows a strong response but the desktop check stays silent, inspect the Scarlett's input mute, volume and profile in Sound settings. If both show a signal and Find input remains silent, check the JACK connections.

## MIDI footswitch

Connect the AIRSTEP by USB MIDI or use an already paired MIDI connection visible to PipeWire. Select its port. Choose a numbered pedal under **MIDI target**, click **Learn** and press one switch. Repeat for each pedal with a different switch. Each mapping works regardless of which target is displayed. **Clear** removes only the selected mapping. Save the board to retain its mappings.

Use a momentary switch sending CC 127 on press and 0 on release. Positive CC values, Note On with positive velocity, and Program Change are accepted. The MIDI channel and message number must match. Zero-value CC and note releases are ignored. A controller alternating 127 and 0 on successive presses will toggle only on alternate presses.

## Latency and routing

The launcher requests 128 frames at 48 kHz. The header shows the actual server settings. At that rate, 128 frames take 2.67 ms per processing block. Total round-trip latency also includes capture, playback, buffering and conversion. Try `PIPEWIRE_LATENCY=64/48000 ./run.sh` for a smaller request, or `PIPEWIRE_LATENCY=256/48000 ./run.sh` if audio crackles. PipeWire may choose a different block size.

If ports are missing, inspect `pw-link -o` for sources and `pw-link -i` for destinations. Check the interface has a duplex profile in system sound settings. Resonance checks ports and links about once a second. If a device changes its name or channel layout, verify the selections. The green dot indicates an active audio connection.

Resonance uses PipeWire device descriptions from `pw-dump` when available and groups physical JACK ports by client as a fallback. Monitor ports are hidden. Enable **Show apps** to include other JACK clients, grouped by application. For an unsupported Neural Amp Modeler architecture, start a separate JACK-compatible NAM host, load the model there, choose the host as Resonance's output device, and route the host's output to the Scarlett. Check the host has no parallel direct guitar connection.

## Licence

Copyright © 2026 [beaug](https://github.com/beaug). Resonance is available under the [MIT Licence](LICENSE). Keep the copyright and permission notices with copies or substantial portions of the software. Third-party NAM captures retain their own licence terms.

## Contributing

Bug reports and pull requests are welcome. For an audio issue, include your OS, interface model, selected input and output, sample rate, buffer size and steps to reproduce. Remove personal information from logs before sharing them.

For a code change, explain what players will notice and run the tests below. Mention any physical audio or MIDI devices you used for additional checks. Keep credentials, local recordings and downloaded NAM captures out of commits.

## Build and test

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build -j2
ctest --test-dir build --output-on-failure
```

The offscreen test links the production engine and UI to simulated JACK ports. A temporary stand-in for pw-loopback tests repeated mute and unmute cycles on a single virtual microphone, master output changes and mute, OBS level adjustments, stereo send, tuner mute, restart and startup failure. It checks automatic startup, saved device recall, disconnection, server recovery, master mute, amplifier gain, EQ, cabinet filtering, bypass, model changes, NAM amp recall, modulation, live reordering, named board recall, missing captures, pitch detection at four sample rates, silent tuning, optional clean monitoring and return to playback, global gain placement, fader persistence and mute, echo timing and decay, simultaneous distortion and delay, independent MIDI switches, NAM inference and local import, device grouping, channel selection across refreshes, stereo routing, failure cleanup, bypass, effect response, MIDI learning and timing, file loops and controls. It writes `build/preview.png`. Live hardware and round-trip latency require a separate desktop test.

### Optional Scarlett routing comparison

If direct USB capture returns exact zeros, close audio apps and run `./check-scarlett.py --compare`. This option temporarily changes the Scarlett's recording routes for USB channels 3 and 4 to Analogue 1 and 2. It leaves channels 1 and 2, playback, gain and phantom power alone. Play at the prompt. Wait for both restoration messages before disconnecting the Scarlett. It saves levels and original route names in `build/scarlett-compare.txt`. If power is lost or the process is forcibly killed, check those original routes and restore them in the ALSA Scarlett Control Panel. The ordinary check without options remains read-only.

### Play through the verified direct route

For the 2i2 4th Gen with the guitar plugged into physical input 1, use `./run.sh --scarlett` to temporarily route Analogue 1 directly to USB capture 3. This replaces Mix C for all apps using that channel during the session. It bypasses the interface's DSP on this channel. No other routes, gain or playback settings are changed. The app selects **Guitar 1** on recognised port layouts. For the Analog Surround 4.0 profile this is input 3 (capture_RL). You can open the app before plugging in the Scarlett. The launcher watches for exactly one matching 2i2 and reapplies the temporary route on reconnection.

Close the app normally before unplugging the Scarlett. The launcher verifies restoration of the original route unless you changed the route yourself. If disconnected or forcibly killed, check the original USB 3 setting in `build/scarlett-session.txt` and restore it with the ALSA Scarlett Control Panel if needed. The in-app direct input option uses `~/.cache/Resonance/scarlett-session.txt`. By default Resonance leaves hardware routing unchanged.
