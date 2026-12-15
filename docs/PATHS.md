# Источники и формат, версия 01.25

Основные категории штатного меню PS4: игры и приложения, сохранённые данные, снимки и видеоклипы, настройки. Это список типов данных, а не утверждение о совместимости нашего архива со штатным восстановлением.

| Пункт | Проверяемые пути | Что сохраняется |
| --- | --- | --- |
| Игры и приложения | `/user/app/<TITLE_ID>/`, `/user/patch/<TITLE_ID>/`, `/user/appmeta/<TITLE_ID>/` | Пакеты, обновления, метаданные |
| Сохранённые данные | `/user/home/<USER_ID>/savedata/`, `savedata_meta/`; `/system_data/savedata/<USER_ID>/db/user/` | Зашифрованные сохранения и справочная копия БД |
| Снимки и видеоклипы | `/user/av_contents/` | Файлы галереи |
| Настройки | `/user/home/<USER_ID>/settings/`, `/user/settings/`, `/system_data/settings/` | Доступные файлы настроек |
| DLC | `/user/addcont/<TITLE_ID>/<CONTENT>/`, `/user/addcont_meta/` | Пакеты дополнений и метаданные, кроме распознанных системных тем |
| Трофеи | `/user/home/<USER_ID>/trophy/` | Локальные файлы трофеев |
| Базы | `/system_data/priv/mms/` | Справочная копия БД, без применения к системе |
| Темы | `/user/addcont/<TITLE_ID>/<CONTENT>/ac.pkg`; `/mnt/sandbox/pfsmnt/*-ac/` | Пакеты с типом системной темы; активный смонтированный снимок с theme.xml |
| Свои файлы | Путь, выбранный в проводнике | Дерево и отдельные файлы |

Отдельные пути могут отсутствовать или быть невидимы процессу. `ENOENT` не означает потерю данных. `/mnt/sandbox/pfsmnt/` содержит активные монтирования, там может не быть других установленных тем. Для темы из смонтированного дерева копируются файлы, это не установочный PKG. Для настроек и БД сохранение файлов не равнозначно работоспособному переносу на другую консоль.

Свой архив: `/data/PS4BACKUP/<слот>/manifest.json`, дерево `user/`, `system_data_ref/`, `themes/`, контроль SHA-256 и части `.partNNN`; на USB он переносится в `PS4/EXPORT/BACKUP/<слот>/`. Штатная PS4 использует `archive.dat` и `archiveXXXX.dat` в похожем каталоге, но иное внутреннее представление. Простое переименование нашего архива в `.dat` не создаёт штатную копию. До появления проверенного декодера и обратимых тестов приложение не загружает и не применяет штатные архивы. Штатное восстановление PS4 удаляет текущие данные; для выборочного восстановления нужен отдельный проверенный механизм.

Источники: [Apollo Save Tool](https://github.com/bucanero/apollo-ps4/blob/main/include/saves.h), [LibOrbisPkg PKG reader](https://github.com/maxton/LibOrbisPkg/blob/master/LibOrbisPkg/PKG/PkgReader.cs), [описание BAR](https://www.psdevwiki.com/ps4/Archive.dat), [Sony](https://www.playstation.com/en-us/support/hardware/ps4-back-up-and-restore-with-external-storage/).
