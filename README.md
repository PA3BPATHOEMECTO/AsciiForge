<div align="center">

# `>_` AsciiForge

### Генератор ASCII-обоев из видео для Wallpaper Engine (Windows 10 / 11)

[![OS](https://img.shields.io/badge/OS-Windows%2010%20%2F%2011-0078D4?style=for-the-badge&logo=windows)]()
[![C++20](https://img.shields.io/badge/C%2B%2B20-Native%20Win32%20%2F%20GDI%2B-3CE8B5?style=for-the-badge&logo=cplusplus)]()
[![Size](https://img.shields.io/badge/Single%20EXE-~518%20KB-2DD4BF?style=for-the-badge)]()
[![Wallpaper Engine](https://img.shields.io/badge/Wallpaper%20Engine-1--Click%20Apply-38BDF8?style=for-the-badge)]()

**AsciiForge** — быстрая настольная студия на нативном C++20 для превращения любых видео и GIF (`.mp4`, `.mov`, `.mkv`, `.webm`, `.gif`) в чёткие **ASCII-обои** с **живым Split-предпросмотром** в реальном времени и установкой в **Wallpaper Engine в 1 клик**.

</div>

---

## ✨ Возможности

- **⚡ Сверхбыстрый рендер через предрасчитанный Glyph Atlas**  
  Вся сетка символов рисуется заранее в памяти на C++ и стримится напрямую в H.264-пайп FFmpeg — ролик на 20–30 секунд в Full HD (`1920×1080`) рендерится за считанные секунды.
- **👁️ Живое Split-сравнение «До / После»**  
  Перетяните видео прямо в окно (`Drag & Drop`), двигайте ползунок сравнения *Original ↔ ASCII*, перематывайте таймлайн и крутите настройки — предпросмотр обновляется мгновенно.
- **🎨 6 готовых стилей + полная кастомизация**
  - **Silver Term** — фирменный матовый угольный фон (`#141819`) + серебристые символы разной плотности (как в эталонных ASCII-обоях)
  - **Matrix Neon** — неоново-зелёный фосфор + свечение и CRT-сканлайны
  - **TrueColor** — сохранение оригинальных цветов видео в каждом символе
  - **Cyber Duo** — градиент Cyan → Magenta
  - **Amber CRT** — тёплый янтарный монитор
  - **Paper Ink** — светлый минималистичный режим с тёмным текстом
- **🎛️ Тонкая настройка:** размер сетки/шрифта, набор символов (*Classic 42*, *Bourke 70*, *Minimal*, *Blocks ░▒▓█*, *Binary 01*), выбор шрифта (`Consolas`, `Cascadia Mono`, `Lucida Console`, `Courier New`), яркость, контраст, гамма, **Edge Boost** (подчёркивание силуэтов фильтром Собеля), выбор своих BG/FG цветов, сканлайны, свечение Bloom, дизеринг, звук и разрешение (`1080p / 2K / 4K / Source` на 24/30/60 FPS).
- **🧩 Интеграция с Wallpaper Engine в 1 кнопку**  
  Автоматически находит установленный Wallpaper Engine (через процесс, реестр, Steam и диски), создаёт готовый проект (`wallpaper.mp4`, `preview.jpg`, `project.json`) в `projects/myprojects/` и сразу применяет его на ваши мониторы.

---

## 🚀 Быстрый старт

1. Скачайте **`AsciiForge.exe`** из раздела Releases.
2. Перетащите видеофайл в окно программы (или нажмите **«Выбрать видео»**).
3. Подберите пресет/плотность сетки и нажмите **«⚡ Сгенерировать и поставить в Wallpaper Engine»** (либо **«💾 Сохранить как MP4»** для экспорта).

> **Примечание:** Для декодирования и кодирования видео используется `ffmpeg.exe`. Если FFmpeg ещё не установлен в системе, программа сама находит его в `PATH` / WinGet или предлагает установить в 1 клик прямо из верхней панели.

---

## 🛠️ Сборка из исходников (Visual Studio 2022)

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

Скрипт собирает:
- `build\AsciiForge.exe` — автономный бинарник (`/O2 /MT`)
- `build\test_ascii.exe` — модульные и сквозные тесты рендеринга
