# Klogg + Error analytics

Этот репозиторий — форк [klogg](https://github.com/variar/klogg) (лог-вьюер на C++/Qt), в который встроена аналитика типовых ошибок. Функционал утилиты [Loger](../Loger) перенесён в GUI: отдельная панель показывает список типовых ошибок, график по выбранному типу, примеры строк и позволяет перейти к нужной строке в логе двойным щелчком.

Базовая версия: klogg `24.11.0`, upstream-коммит `25c7de6d8f6da2ce6a00882e5af70b4f331af4c5`.

![Error analytics в klogg](docs/error-analytics.png)

## Как открыть

- Меню **Tools → Error analytics**.
- Или запустить klogg сразу с анализом первого файла:

```bash
klogg --error-analytics examples/error_analytics.log
```

Панель открывается автоматически при первом открытом файле, её можно двигать, закрывать и открывать снова; при переключении вкладок она анализирует файл активной вкладки.

## Что умеет

- **Форматы:** Erlang/OTP logger (строки вида `2026-12-13 22:41:49.223648<0.401784.0> [error][sys,ktls] ...`), ISO/generic, syslog, строки без времени, многострочные crash report’ы.
- **Типизация:** из сообщения удаляются pid, числа, бинарники, IP, UUID, пути; тип исключения (`badarg`, `timeout`, `enospc`, `nxdomain`, …) и место падения берутся из стека Erlang.
- **Группировка:** по шаблону (по умолчанию), по месту падения, по модулю, по сообщению — переключается в панели.
- **Уровни:** только ошибки, ошибки + предупреждения, все уровни.
- **График:** количество событий по времени, шаг выбирается автоматически (от секунд до дней). При наведении показывается точный интервал и число событий; щелчок по столбцу фильтрует лог до событий этого интервала.
- **Примеры:** до трёх реальных строк на тип (это иллюстрация, а не все события); двойной щелчок по примеру переходит к строке в основном окне klogg. Все события типа — через **Show all events** или двойной щелчок по строке типа.
**Фильтр:** двойной щелчок по строке типа или кнопка **Show all events** показывает в нижней панели klogg все события, вошедшие в этот тип (режим Marks).
- **Анализ в фоне:** файл читается в отдельном потоке, UI не блокируется; для больших файлов показывается индикатор занятости.

## Что добавлено в код

```
src/analytics/
  include/erroranalytics.h          модель результата и API анализатора
  src/erroranalytics.cpp            парсинг, нормализация, группировка, корзины времени
  include/errorchartwidget.h        график на QPainter (без Qt Charts)
  src/errorchartwidget.cpp
  include/erroranalyticsdock.h      панель QDockWidget
  src/erroranalyticsdock.cpp
tests/unit/erroranalytics_test.cpp  тесты Catch2
docs/error-analytics.png            скриншот
```

Изменения в существующих файлах:

- `src/CMakeLists.txt` — подключение библиотеки `klogg_analytics`.
- `src/ui/CMakeLists.txt` — линковка с UI.
- `src/ui/include/mainwindow.h`, `src/ui/src/mainwindow.cpp` — action в меню Tools, dock, переход к строке.
- `src/ui/include/crawlerwidget.h`, `src/ui/src/crawlerwidget.cpp` — `selectLine()`.
- `src/app/cli.h`, `src/app/main.cpp` — флаг `--error-analytics`.

## Готовая сборка для Ubuntu / Mint

В каталоге `dist/klogg-error-analytics-linux-x86_64/` лежит переносимая сборка:

- `klogg` — исполняемый файл (ELF, generic x86-64);
- `lib/` и `plugins/` — Qt 5.15.8 и зависимости;
- `run-klogg.sh` — запуск без установки;
- `README.txt` — требования и запуск.

Требования: Ubuntu 18.04+ / Linux Mint 19+, x86_64, glibc >= 2.17, X11 или XWayland. Собрано с sysroot glibc 2.17; проверено на glibc 2.36 (Debian 12).

```bash
cd dist/klogg-error-analytics-linux-x86_64
./run-klogg.sh --error-analytics examples/error_analytics.log
```

Архив: `dist/klogg-error-analytics-linux-x86_64.tar.gz`.

## AppImage

Готовый AppImage: `dist/Klogg-24.11.0-error-analytics-x86_64.AppImage` (36 МБ).

```bash
chmod +x dist/Klogg-24.11.0-error-analytics-x86_64.AppImage
dist/Klogg-24.11.0-error-analytics-x86_64.AppImage --error-analytics app.log
```

Внутри: бинарник, Qt 5.15.8, плагины xcb/offscreen, иконка и desktop-файл.
Требуется FUSE 2; если его нет — `--appimage-extract-and-run` или
`sudo apt install libfuse2` (Ubuntu 24.04: `libfuse2t64`).

## Сборка

Нужны Qt 5.15 (или Qt 6), CMake, компилятор C++17 с поддержкой Qt, Boost headers, Ragel.

```bash
sudo apt install build-essential cmake qtbase5-dev libboost-all-dev ragel
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DKLOGG_USE_HYPERSCAN=OFF \
  -DKLOGG_USE_VECTORSCAN=OFF \
  -DKLOGG_USE_LTO=OFF
cmake --build build
./build/output/klogg
```

`KLOGG_USE_HYPERSCAN=OFF` и `KLOGG_USE_VECTORSCAN=OFF` не обязательны, но заметно упрощают сборку: анализ ошибок использует обычные `QRegularExpression`, а не Hyperscan.

## Тесты

```bash
cmake -S . -B build -DKLOGG_BUILD_TESTS=ON
cmake --build build --target klogg_tests
QT_QPA_PLATFORM=offscreen ./build/output/klogg_tests "[analytics]"
```

Покрыто: извлечение типов, фильтр уровней, группировка по месту падения, склейка многострочных crash report’ов, ошибка чтения файла.

## Ограничения

- Анализируется один файл (активная вкладка), а не все открытые сразу.
- Файл читается как UTF-8; для не-UTF-8 логов часть сообщений может отображаться с заменами.
- Панель не обновляется автоматически в режиме follow — есть кнопка **Analyze**.
- Очень большие файлы обрабатываются потоково, но без точного прогресса (индикатор занятости).
- Новые строки интерфейса — на английском, как и остальной интерфейс klogg; при необходимости их можно добавить в `src/app/i18n/en.ts`.

## Лицензия

Klogg распространяется под GPLv3 или более поздней версией. Новый модуль входит в тот же проект и распространяется на тех же условиях. Логика парсинга/нормализации — порт Loger (MIT), что совместимо с GPLv3.
