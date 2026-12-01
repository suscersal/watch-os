#!/usr/bin/env bash
# Убирает firmware_backup.bin из git, файл остаётся на диске в backup/ (см. docs/firmware-backup.md).
set -euo pipefail
cd "$(dirname "$0")/.."
if [ ! -f firmware_backup.bin ] && [ ! -f backup/firmware_backup.bin ]; then echo "firmware_backup.bin не найден"; exit 1; fi
mkdir -p backup
[ -f firmware_backup.bin ] && mv firmware_backup.bin backup/firmware_backup.bin
git rm --cached --ignore-unmatch -q firmware_backup.bin
git add .gitignore docs/firmware-backup.md
git commit -m "Убрать firmware_backup.bin из репозитория (хранится в backup/ и в релизе)"
echo "Готово. Загрузите образ в релиз:"
echo "  gh release create backup firmware_backup_16MB.bin.gz --title 'Резервный образ флеша' --notes 'см. docs/firmware-backup.md'"
