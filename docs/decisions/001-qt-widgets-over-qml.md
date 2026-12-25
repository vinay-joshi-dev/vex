# ADR 001: Qt 6 Widgets over Qt Quick (QML)

- **Status:** Accepted
- **Date:** 2026-12-25

## Context

ChronoVault requires a dense, responsive, native-feeling desktop engineering UI featuring multi-column file trees, version tables, chunk inspection grids, custom storage distribution bars, native file dialogs, and keyboard-centric navigation.

## Decision

Use **Qt 6 Widgets** (`Qt6::Widgets`, `Qt6::Svg`) styled via a centralized dark-graphite QSS design system and custom `QPainter` data widgets, backed by `QAbstractItemModel` adapters over `VaultController`.

## Rationale

- `QTreeView` / `QTableView` provide battle-tested virtualized scrolling for large snapshot trees.
- Pure C++23 compile-time type safety without a split QML/JS runtime layer.
- Lower memory footprint and crisp native DPI/font rendering on Windows 10/11 and Linux.
