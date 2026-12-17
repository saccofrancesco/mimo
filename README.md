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
- **Charging reaction** – When USB power connects, Mimo glances up toward the port, squeezes its eyes shut, and springs awake.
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
| Swipe up | Shows Surprised. |
| Swipe down | Shows Sleepy. |
| Tilt the device | Moves Mimo's gaze with the StopWatch. |
| Shake the device | Triggers a dizzy reaction. |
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
skeptical
determined
sheepish
content
```

Add a playback prefix to choose how an expression plays:

```text
once happy
loop dizzy
pingpong excited
```

Without a prefix, temporary expressions play once and return to Mimo's current base expression. Persistent expressions such as `idle`, `listening`, and `thinking` stay active.

Play an activity on demand with one of these commands:

```text
activity wink
activity comfortable
activity underneath
activity itch
activity failed wink
activity wink retry
```

Activities play once, return to the base expression, and yield to touch.
Mimo also plays them occasionally on its own while idle. After a failed
wink, leave Mimo idle for a bit to see it try again.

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
