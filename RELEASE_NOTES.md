# klogg 24.11.0 + Error analytics

Fork of [klogg](https://github.com/variar/klogg) 24.11.0 with an **Error analytics** dock.

## Highlights

- Parses Erlang/OTP logger, ISO, syslog and bare log lines.
- Groups errors by exception kind, crash site, origin module and normalized message.
- Per-type time chart; hover shows the exact time interval and event count.
- Double-click a type to filter the log to **all events of that type**.
- Click a chart bucket to filter to the events of that time interval.
- Log timestamps without an explicit timezone are treated as UTC (toggle available).
- Native Qt dock; analysis runs in a background thread.

## Linux assets

- `Klogg-24.11.0-error-analytics-x86_64.AppImage`
- `klogg-error-analytics_24.11.0-1_amd64.deb`

### Install .deb

```bash
sudo apt install ./klogg-error-analytics_24.11.0-1_amd64.deb
klogg
```

The package installs into `/opt/klogg-error-analytics`, provides `/usr/bin/klogg`,
and conflicts with the distribution `klogg` package.

### Run AppImage

```bash
chmod +x Klogg-24.11.0-error-analytics-x86_64.AppImage
./Klogg-24.11.0-error-analytics-x86_64.AppImage
```

Requires FUSE 2; alternatively use `--appimage-extract-and-run`.

## Build

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DKLOGG_USE_HYPERSCAN=OFF -DKLOGG_USE_VECTORSCAN=OFF \
  -DKLOGG_USE_LTO=OFF
cmake --build build
```

See [FORK.md](FORK.md) for details and tests.

## Upstream

Base: klogg 24.11.0, upstream commit `25c7de6d8f6da2ce6a00882e5af70b4f331af4c5`.
