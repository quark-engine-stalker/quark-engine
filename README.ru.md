<p align="center">
  <img src="docs/assets/perf.png" alt="Performance" width="100%">
</p>

<p align="center">
  <a href="README.md">English</a> & <b>Русский</b>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/status-OPEN_BETA-c2df77?style=flat-square&amp;labelColor=171d20" alt="Open beta">
  <img src="https://img.shields.io/badge/platform-Windows_x64-8ca6b8?style=flat-square&amp;labelColor=171d20" alt="Windows x64">
  <img src="https://img.shields.io/badge/renderer-DX11_%2F_AVX-8ca6b8?style=flat-square&amp;labelColor=171d20" alt="DirectX 11 / AVX">
</p>

<p align="center">
  <b>Приоритет разработки значительное повышение производительности, добавление новых полезных фич и улучшение общей стабильности движка</b>
</p>

<p align="center">
  <a href="https://github.com/quark-engine-stalker/quark-engine/releases">Скачать / Releases</a> &
  <a href="#установка-и-требования">Установка</a> &
  <a href="CHANGELOG.ru.md">История изменений</a> &
  <a href="#документация">Документация</a>
</p>

---

## Поддержка и список изменений

Движок тестируется на **STALKER: Anomaly 1.5.3** и **STALKER: GAMMA 0.9.5.1**.
История обновлений: [CHANGELOG.ru.md](CHANGELOG.ru.md).

## Установка и требования

Ваш процессор должен быть с поддержкой **AVX**, также установите & обновите библиотеки [Microsoft Visual C++ Redistributable x64](https://aka.ms/vs/17/release/vc_redist.x64.exe).

1. Убедитесь, что STALKER: Anomaly 1.5.3 и STALKER: GAMMA 0.9.5.1 установлены корректно
2. **Сделайте резервную копию** папки `Anomaly\bin` и папки `Anomaly\gamedata` на всякий случай
3. Скачайте последний архив `AnomalyDX11AVX.rar` со [страницы релизов](https://github.com/quark-engine-stalker/quark-engine/releases) и распакуйте его
4. Скопируйте `AnomalyDX11AVX.exe`, `AnomalyDX11AVX.pdb` и `nvngx_dlss.dll` в папку `Anomaly\bin` с заменой существующих файлов. `nvngx_dlss.dll` должен лежать в той же папке где находится `AnomalyDX11AVX.exe`, без него DLSS не работает
5. Скопируйте папку `gamedata` из архива в корень папки `Anomaly` (рядом с `bin`) с заменой существующих файлов
6. Запустите через MO2 (Mod Organizer) **Anomaly Launcher**, включите **Support for AVX CPU** и **Delete Shader Cache** и запустите игру. Шейдеры перекомпилируются при первом запуске
7. В движке есть собственная панель. Введите в консоль `quark_panel` или `Fn + F10` для ImGUI, чтобы открыть её (в ней есть настройки REFLEX, DLSS, FSR и многое другое)

Настройки графики рекомендуется оставить по умолчанию. При ошибках приложите к сообщению о проблеме логи из папки `AppData\Roaming\QUARK-ENGINE\ERROR` и отправьте все это нам в Discord

<p align="center">
  <img src="docs/assets/install-replace.png" alt="замена файлов" width="655">
  <img src="docs/assets/gamedata.png" alt="замена gamedata" width="655">
  <img src="docs/assets/Launcher.png" alt="запуск через лаунчер" width="655">
</p>

## Исходники и сборка

```text
quark-engine/
├── src/                 # Основной код движка
│   ├── 3rd party/       # Сторонние библиотеки и их исходники
│   └── QUARK-ENGINE.sln
├── sdk/                 # Заголовки, исходники кодеков, библиотеки для линковки
├── docs/assets/         # Оформление README и иллюстрация установки
├── licenses/            # Лицензионные тексты зависимостей
├── CHANGELOG.md         # История версий на английском
├── CHANGELOG.ru.md      # История версий на русском
└── License.txt          # Условия распространения X-Ray
```

Основная конфигурация: **`DX11-AVX | x64`**. В [руководстве по сборке](BUILDING.ru.md) есть команда MSBuild и инструкция по сборке через [GitHub Actions](BUILDING.ru.md#сборка-через-github-actions).

## Документация

| Документ | English | Русский |
| :--- | :--- | :--- |
| Обзор проекта и установка | [README](README.md) | [README](README.ru.md) |
| Сборка из исходников | [Building](BUILDING.md) | [Сборка](BUILDING.ru.md) |
| История версий | [Changelog](CHANGELOG.md) | [История изменений](CHANGELOG.ru.md) |

## Лицензия и исходный код

Оригинальный X-Ray Engine, разработанный для серии игр S.T.A.L.K.E.R., является интеллектуальной собственностью **GSC Game World**. Условия использования, модификации и распространения исходного кода определены в [License.txt](License.txt)
QUARK-ENGINE - независимый некоммерческий проект, основанный на [X-Ray Monolith](https://github.com/themrdemonized/xray-monolith), направленный на дальнейшее развитие и совершенствование движка
