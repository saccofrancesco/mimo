<div align="center">
  <h1>Mimo: An Interactive Avatar for M5Stack StopWatch</h1>
</div>

<p align="center">
  <a href="https://buymeacoffee.com/saccofrancesco">
    <img src="https://img.shields.io/badge/Buy%20Me%20a%20Coffee-ffdd00?style=for-the-badge&logo=buy-me-a-coffee&logoColor=black" alt="Buy Me a Coffee">
  </a>
</p>

<h4 align="center">An expressive C++ avatar for the M5Stack StopWatch, with animated moods, touch and motion reactions, and haptic feedback.</h4>

<p align="center">
  <img src="https://img.shields.io/github/contributors/saccofrancesco/mimo?style=for-the-badge" alt="Contributors">
  <img src="https://img.shields.io/github/forks/saccofrancesco/mimo?style=for-the-badge" alt="Forks">
  <img src="https://img.shields.io/github/stars/saccofrancesco/mimo?style=for-the-badge" alt="Stars">
</p>

<p align="center">
  <a href="#tldr">TL;DR</a> •
  <a href="#animations">Animations</a> •
  <a href="#key-features">Key Features</a> •
  <a href="#interactions">Interactions</a> •
  <a href="#quickstart">Quickstart</a> •
  <a href="#serial-commands">Serial Commands</a> •
  <a href="#credits--acknowledgements">Credits</a> •
  <a href="#license">License</a>
</p>

---

## 📌 TL;DR

Mimo turns the round screen of the M5Stack StopWatch into an expressive little companion. It reacts to taps, swipes, device movement, and charging with animated expressions and vibration feedback.

---

## Animations

Meet Mimo on the StopWatch's circular screen. These looping previews show all
twelve expressions and the charging reaction. Select any animation to open its
466 × 466, 60 fps video.

<table>
  <tr>
    <td align="center"><strong>Idle</strong><br><a href="docs/animations/idle.mp4"><img src="docs/animations/idle.gif" width="240" height="240" alt="Mimo looking around"></a></td>
    <td align="center"><strong>Listening</strong><br><a href="docs/animations/listening.mp4"><img src="docs/animations/listening.gif" width="240" height="240" alt="Mimo leaning in to listen"></a></td>
    <td align="center"><strong>Thinking</strong><br><a href="docs/animations/thinking.mp4"><img src="docs/animations/thinking.gif" width="240" height="240" alt="Mimo pondering"></a></td>
  </tr>
  <tr>
    <td align="center"><strong>Happy</strong><br><a href="docs/animations/happy.mp4"><img src="docs/animations/happy.gif" width="240" height="240" alt="Mimo smiling"></a></td>
    <td align="center"><strong>Excited</strong><br><a href="docs/animations/excited.mp4"><img src="docs/animations/excited.gif" width="240" height="240" alt="Mimo bouncing with excitement"></a></td>
    <td align="center"><strong>Curious</strong><br><a href="docs/animations/curious.mp4"><img src="docs/animations/curious.gif" width="240" height="240" alt="Mimo inspecting something"></a></td>
  </tr>
  <tr>
    <td align="center"><strong>Confused</strong><br><a href="docs/animations/confused.mp4"><img src="docs/animations/confused.gif" width="240" height="240" alt="Mimo looking puzzled"></a></td>
    <td align="center"><strong>Angry</strong><br><a href="docs/animations/angry.mp4"><img src="docs/animations/angry.gif" width="240" height="240" alt="Mimo narrowing its eyes"></a></td>
    <td align="center"><strong>Surprised</strong><br><a href="docs/animations/surprised.mp4"><img src="docs/animations/surprised.gif" width="240" height="240" alt="Mimo opening its eyes wide"></a></td>
  </tr>
  <tr>
    <td align="center"><strong>Sad</strong><br><a href="docs/animations/sad.mp4"><img src="docs/animations/sad.gif" width="240" height="240" alt="Mimo looking down sadly"></a></td>
    <td align="center"><strong>Sleepy</strong><br><a href="docs/animations/sleepy.mp4"><img src="docs/animations/sleepy.gif" width="240" height="240" alt="Mimo drifting to sleep"></a></td>
    <td align="center"><strong>Dizzy</strong><br><a href="docs/animations/dizzy.mp4"><img src="docs/animations/dizzy.gif" width="240" height="240" alt="Mimo reacting to a shake"></a></td>
  </tr>
  <tr>
    <td colspan="3" align="center"><strong>Charging</strong><br><a href="docs/animations/charging.mp4"><img src="docs/animations/charging.gif" width="240" height="240" alt="Mimo gathering energy, pulsing, and relaxing"></a><br>A slow energy boost, then back to normal.</td>
  </tr>
</table>

Previews use the firmware renderer. See [preview generation](docs/animations/README.md)
for formats and regeneration commands.

---

## 💡 Why Mimo Stands Out

- **A face with personality** – Twelve expressions, blinking, ambient attention, and smooth transitions bring Mimo to life.
- **Made for the StopWatch** – Uses its round AMOLED display, touchscreen, IMU, USB power detection, and vibration motor. Wear it with the USB port and lanyard hole at the top.
- **Interactive by design** – Touch, gestures, tilt, and shakes each give Mimo a different way to respond.
- **Built with C++ and PlatformIO** – A small firmware project using M5Stack's device libraries.

---

## 🔑 Key Features

- **Animated expressions** – Idle, listening, thinking, happy, excited, curious, confused, angry, surprised, sad, sleepy, and dizzy.
- **Idle personality** – After each automatic action, Mimo rests for a random 2.5–5.5 seconds, then looks around or plays Listening, Thinking, Excited, Curious, Confused, or Sad. A shuffled set gives every action a turn and prevents consecutive repeats. Blinking has its own rhythm; held tilt does not pause automatic playback.
- **Touch reactions** – Tap, hold, and swipe to change expressions or move Mimo's gaze.
- **Motion reactions** – Tilt the StopWatch to guide Mimo's gaze or shake it to trigger a dizzy reaction.
- **Charging reaction** – When USB power connects, Mimo gives a short vibration as it notices the connector, gathers energy, bobs through three lively pulses, smiles, and settles back to normal in about six seconds.
- **Haptic feedback** – The built-in vibration motor responds to key interactions.
- **Serial control** – Trigger expressions from a serial monitor or another serial client.

---

## 🎮 Interactions

| Input | Mimo's response |
| --- | --- |
| Touch and move | Mimo's gaze follows your finger. |
| Single tap | Shows Happy. |
| Double tap | Shows Surprised. |
| Hold | Shows Angry. |
| Swipe left or right | Plays a neighboring expression, then returns to the base face. |
| Swipe up | Shows Excited. |
| Swipe down | Shows Sleepy. |
| Tilt the device | Moves Mimo's gaze with the StopWatch. |
| Shake the device | Shake back and forth horizontally, vertically, or diagonally. Rapid swings are remembered in order; the eyes bounce and squash against the rim, then keep coasting for several seconds after you stop. |
| Connect USB power | Plays the charging reaction once. |

---

## ⚡ Quickstart

You’ll need an [M5Stack StopWatch](https://docs.m5stack.com/en/core/StopWatch), a USB Type-C data cable, [Git](https://git-scm.com/), and [PlatformIO Core](https://platformio.org/install/cli).

```bash
# Clone this repository
git clone https://github.com/saccofrancesco/mimo.git
cd mimo

# Build the firmware (PlatformIO installs the pinned libraries automatically)
pio run -e m5stack-stopwatch

# Find the StopWatch serial port
pio device list

# Replace <PORT> with the port shown above, then upload
pio run -e m5stack-stopwatch --target upload --upload-port <PORT>

# Open the serial monitor
pio device monitor --port <PORT> --baud 115200
```

On macOS, the port usually looks like `/dev/cu.usbmodem...`; on Windows, it looks like `COMx`.

The PlatformIO environment uses the generic `esp32s3box` board profile. The pinned M5GFX library detects the StopWatch during display initialization; this project does not set a `BOARD_ID` build flag. The 16 MB partition layout is selected in `platformio.ini`.

With the PlatformIO VS Code extension, IntelliSense and debug settings are generated locally. Those settings contain machine-specific paths and are ignored by Git.

If the board does not start after upload, enter download mode by connecting it over USB and holding the power/reset button until the internal green LED lights or blinks, then release it and retry the upload. See the [official StopWatch documentation](https://docs.m5stack.com/en/core/StopWatch).

---

## 🎨 Local eye colors

The tracked root file `mimo.local.h` contains three profiles. `DEFAULT` keeps
the original white eyes (`0xFFFF`) and black pupils (`0x0000`). `YELLOW` uses
warm yellow eyes with darker amber pupils; `PURPLE` uses soft lavender eyes
with deep violet pupils. Eye and pupil colors are stored as RGB565 hexadecimal
values. To convert 8-bit RGB components (`r`, `g`, `b`) to RGB565, use
`((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)`. Keep the pupil darker than
the eye so it remains visible. The spinning rings in the dizzy animation use
the active profile's eye and pupil colors automatically.

For a temporary test, change `MIMO_SELECTED_PROFILE` near the top of
`mimo.local.h` before building. Choose one line:

```cpp
#define MIMO_SELECTED_PROFILE MIMO_PROFILE_DEFAULT
// Change DEFAULT to MIMO_PROFILE_YELLOW or MIMO_PROFILE_PURPLE when testing.
```

Then use the build or upload command in Quickstart. The selected profile is
compiled into the firmware, so build and flash again whenever you switch
profiles. This lets you flash the yellow theme to one StopWatch and the purple
theme to the other, while returning to the default theme by selecting
`MIMO_PROFILE_DEFAULT`.

To add another profile, define a unique profile ID and its eye/pupil colors in
`mimo.local.h`, then add a matching `#elif` branch in the profile selection
block. For example, define `MIMO_PROFILE_THIRD 3`, `MIMO_THIRD_EYE_COLOR`, and
`MIMO_THIRD_PUPIL_COLOR`, then map those colors to `MIMO_EYE_COLOR` and
`MIMO_PUPIL_COLOR` in the new branch.

## ⌨️ Serial Commands

Send an expression name followed by a newline at **115200 baud**. Commands are case-insensitive. Aliases are shown in parentheses.

```text
idle (neutral)
listening (listen)
thinking (think)
happy (smile)
excited (excite)
curious (curiosity)
confused (confuse)
angry
surprised (surprise)
sad
sleepy (sleep)
dizzy
```

Add a playback prefix to choose how an expression plays:

```text
once happy
loop dizzy
pingpong excited
```

Without a prefix, temporary expressions play once and return to Mimo's current base expression. Persistent expressions such as `idle`, `listening`, and `thinking` stay active.

---

## 📬 Emailware: Share Your Thoughts

Mimo is [emailware](https://en.wiktionary.org/wiki/emailware). If you try it or have an idea for it, I’d love to hear from you!

Send feedback to: **[francescosacco.github@gmail.com](mailto:francescosacco.github@gmail.com)**

---

## 🙏 Like Mimo? Support the Project

If you enjoy this project:

* ⭐️ Star the repo
* 🧃 [Buy me a coffee](https://www.buymeacoffee.com/saccofrancesco)
* 💌 Share your feedback by email

---

## 🧠 Credits & Acknowledgements

Mimo is built with C++ and [PlatformIO](https://platformio.org/) and uses these M5Stack libraries:

* [M5Unified 0.2.20](https://github.com/m5stack/M5Unified/tree/0.2.20)
* [M5GFX 0.2.27](https://github.com/m5stack/M5GFX/tree/0.2.27)
* [M5PM1 1.0.7](https://github.com/m5stack/M5PM1)
* [M5IOE1 1.0.9](https://github.com/m5stack/M5IOE1)

---

## 📎 You Might Also Like...

Check out more projects by the same author:

* [gitsloth](https://github.com/saccofrancesco/gitsloth): A lightweight Rust CLI for generating Conventional Commit messages with OpenAI.
* [Slipstream](https://github.com/saccofrancesco/slipstream): A Formula 1 dashboard for results, standings, schedules, and lap comparisons.

---

## 📜 License

This project is licensed under the [MIT License](LICENSE).

---

> GitHub [@saccofrancesco](https://github.com/saccofrancesco)
