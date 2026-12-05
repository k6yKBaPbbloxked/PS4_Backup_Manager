# PKG_BACKUP — PS4 Non-Destructive Backup & Restore Manager

Резервное копирование и неразрушающее восстановление данных PS4 по аналогии со штатной утилитой (`PS4/EXPORT/BACKUP/`), **без инициализации консоли и без удаления существующих игр, профилей и сохранений**.

## Возможности
- **Экранный интерфейс на ТВ (`1920x1080` VideoOut)** + системные всплывающие уведомления PS4.
- **Полный и быстрый бэкап** в `/mnt/usbX/PS4/EXPORT/BACKUP/YYYYMMDD_HHMMSS_NNN/`:
  - Игры (`/user/app`), патчи (`/user/patch`), метаданные (`/user/appmeta` + `param.sfo`).
  - Дополнения DLC (`/user/addcont`, `/user/addcont_meta`) и лицензии (`/user/license`).
  - Сохранения пользователей (`/user/home/<uid>/savedata`, `savedata_meta`), трофеи (`trophy`) и медиафайлы (`/user/av_contents`).
  - Референсная копия системных БД (`app.db`, `savedata.db`).
- **Поддержка FAT32 и exFAT**: файлы крупнее `3.95 ГБ` автоматически режутся на `.part000`, `.part001`, ... при экспорте и склеиваются обратно при восстановлении.
- **Неразрушающее восстановление (Merge)**:
  - Регистрирует восстановленные `.pkg` через `sceAppInstUtilAppInstallPkg`, сохраняя все уже установленные игры в `app.db`.
  - Автоматически привязывает сейвы к активному локальному `User ID` (если перенос идет на другой профиль/консоль) и сохраняет заменяемые файлы с расширением `.bak`.

## Сборка (OpenOrbis PS4 Toolchain)
Распакуйте содержимое архива в корень папки `PKG_BACKUP/` (рядом с `ps4-libjbc/` и `assets/`) и выполните:
```bash
export OO_PS4_TOOLCHAIN=/opt/OpenOrbis/PS4Toolchain
make clean && make
```
Ожидаемое имя артефакта сборки: `PS4_Custom_Backup.pkg`. Успешная компиляция и запуск на конкретной версии прошивки должны быть подтверждены GitHub Actions и тестированием на консоли.


## Статус проверки

Этот архив подготовлен для загрузки в приватный GitHub-репозиторий. Исходники и конфигурация CI просмотрены, но полноценная сборка OpenOrbis и тестирование на PS4 в этой среде не выполнялись. Поэтому до успешного завершения GitHub Actions и проверки на тестовой консоли пакет нельзя считать проверенным или безопасным для восстановления реальных данных.

Создание бэкапа теперь использует уникальное имя слота с секундами и порядковым суффиксом, чтобы новая копия не попадала в существующую папку. Это защищает предыдущий слот от случайного перезаписывания при повторном запуске в ту же минуту.

Важно: текущий интерфейс пока предлагает фиксированные режимы Full Backup / Quick Backup / Restore, а не отдельный переключатель «не включать аккаунты». При этом код бэкапа сохраняет отдельные каталоги сохранений и трофеев, а не делает полный экспорт данных учётной записи PSN. Перед использованием восстановления следует проверить поведение на тестовых данных.


## Build pipeline corrections (CI)

The CI workflow now pins OpenOrbis v0.5.4 and verifies the published SHA-256 before extraction. It separately downloads the Linux `PkgTool.Core` CLI from LibOrbisPkg, checks for `create-fself`, `create-gp4`, and `PkgTool.Core`, then compiles and packages the app.

The Makefile uses the documented `create-fself --eboot` option and `create-gp4 --files` packaging flow. The resulting package is renamed to `PS4_Custom_Backup.pkg` for a stable Actions artifact name.

**Verification status:** this archive has not yet been run through GitHub Actions and has not been installed or tested on a PS4. A successful CI run is still required to confirm that the C sources compile and that the package is accepted by the console. Do not use it to restore important data until tested on a spare/test profile.


## CI extraction fix

The OpenOrbis release tarball contains a nested `OpenOrbis/PS4Toolchain` directory. CI now discovers `link.x` recursively and sets `OO_PS4_TOOLCHAIN` to the directory containing it, rather than assuming it is at the extraction root. This addresses the observed Actions failure after the archive checksum passed.


## Ограничение проверки свободного места

В OpenOrbis v0.5.4 обычное приложение PS4 не получает достоверный объём свободного места через `statfs`; SDK-шный `statvfs` также не даёт надёжных данных. Поэтому сборка не импортирует эти функции: интерфейс показывает `N/A`, а предварительная проверка размера резервной копии отключена. Если накопитель заполнится во время копирования, операция завершится ошибкой записи (`ENOSPC`); проверяйте свободное место на USB и внутреннем накопителе средствами PS4 до запуска.
