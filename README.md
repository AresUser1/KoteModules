# 🐾 KoteModules — Официальный репозиторий модулей Kotogram

<p align="center">
  <img src="https://img.shields.io/badge/Platform-Android%20arm64--v8a%20(16KB)%20%7C%20armeabi--v7a-brightgreen?style=for-the-badge&logo=android" alt="Platform" />
  <img src="https://img.shields.io/badge/ABI-Native%20ABI%203-blue?style=for-the-badge" alt="ABI" />
  <img src="https://img.shields.io/badge/Kotogram-v0.4.31%2B%20(Host%20128)-orange?style=for-the-badge" alt="Kotogram Version" />
  <img src="https://img.shields.io/badge/SDK-v0.4.17-7F52FF?style=for-the-badge" alt="SDK Version" />
  <img src="https://img.shields.io/badge/License-MIT-purple?style=for-the-badge" alt="License" />
</p>

Добро пожаловать в официальный каталог модулей для клиента и юзербота **Kotogram / KoteLoader**.  
Здесь собраны высокопроизводительные скомпилированные нативные C/C++ модули (`.so`, ABI 3), созданные специально для Kotogram и готовые к установке в 1 клик прямо внутри приложения или через Telegram.

---

## 📦 Каталог модулей (107 шт., 100% RU / EN)

| Модуль | Тип | Версия | Команды | Описание |
| :--- | :---: | :---: | :--- | :--- |
| **[administration](src/administration.cpp)** | `Native .so` | `v1.3.2` | `.admin`, `.unadmin`, `.unrank`, `.untag`, `.rank`, `.adminhelp`, `.admincfg`, `.adminsettings` | Управление администраторами через реальные MTProto-запросы, шаблоны и панели |
| **[afk](src/afk.cpp)** | `Native .so` | `v2.2.1` | `.afk`, `.unafk`, `.afkexc`, `.setstatus`, `.removestatus` | Модуль автоматического ответа (AFK). Включает в себя кулдаун ответов в ЛС и систему исключений. |
| **[akinator](src/akinator.cpp)** | `Native .so` | `v1.4.3` | `.aki`, `.akinator`, `.aiaki`, `.akiproxy`, `.akistop` | Акинатор (Официальный сайт + ИИ GPT-4o) угадает любого персонажа по вопросам (by kote). |
| **[amnesty](src/amnesty.cpp)** | `Native .so` | `v1.0.0` | `.amnesty`, `.amnistia` | Модуль для массового разбана пользователей в чате или в ЛС (амнистия) (by kote). |
| **[aniliberty](src/aniliberty.cpp)** | `Native .so` | `v1.1.0` | `.aniliberty`, `.arandom`, `.anilib_search` | Поиск и выбор случайного аниме из базы AniLiberty с постерами (C++ ABI 3). |
| **[anisearch](src/anisearch.cpp)** | `Native .so` | `v1.0.0` | `.anisearch`, `.aser` | Поиск названия, серии и тайм-кода аниме по скриншоту кадра через Trace.moe (by kote). |
| **[auto_manager](src/auto_manager.c)** | `Native .so` | `v1.3.2` | `.autread`, `.autreadlist`, `.autreadnow`, `.autoapprove`, `.autoapprovelist`, `.amtwins` | Автоматизация: авточтение сообщений, твинки и управление заявками. |
| **[autolast](src/autolast.cpp)** | `Native .so` | `v1.9.0` | `.addlastchat`, `.rmlastchat`, `.addlastuser`, `.rmlastuser`, `.lastadmin`, `.lasthard`, `.listlast` | Продвинутый 'ласт' автоответчик для игр (готовы / го) с хардмодом (C++ ABI 3). |
| **[autoresponder](src/autoresponder.cpp)** | `Native .so` | `v2.5.1` | `.pm`, `.pmignore` | Продвинутый автоответчик для ЛС с Rich Text, медиа и кулдауном (C++ ABI 3). |
| **[bakufarm](src/bakufarm.cpp)** | `Native .so` | `v2.0.3` | `.bakufarm`, `.bfarm`, `.bakubuffs`, `.bbuffs`, `.stopbakufarm`, `.bakufarmstop` … (9 команд) | BakuFarm — полностью асинхронный автофарм Mafia Baku Black 1 & 2 на таймерах хоста (не блокирует остальные команды юзербота!). |
| **[bakusearch](src/bakusearch.cpp)** | `Native .so` | `v1.1.0` | `.baku` | Помощник для ведущих мафии (Baku). Поиск не проголосовавших игроков. |
| **[banall](src/banall.cpp)** | `Native .so` | `v1.1.0` | `.banall`, `.kickall` | Очистка чата с отчётом по участникам и причинам пропуска. |
| **[banword](src/banword.cpp)** | `Native .so` | `v1.1.1` | `.bwadd`, `.bwdel`, `.bwon`, `.bwoff`, `.bword`, `.bwlist` | Модуль для управления запрещёнными словами в чате. |
| **[botcleaner](src/botcleaner.cpp)** | `Native .so` | `v1.0.1` | `.guestbotcleaner`, `.inlinebotcleaner`, `.botcleaner` | Автоудаление сообщений от гостевых и инлайн-ботов в группах (by @pixelazer_modules). |
| **[calculator](src/calculator.cpp)** | `Native .so` | `v1.3.1` | `.calc` | Безопасный математический калькулятор с парсером выражений (C++ ABI 3). |
| **[chat](src/chat.cpp)** | `Native .so` | `v1.1.1` | `.userid`, `.chatid`, `.kickme`, `.users`, `.admins`, `.bots` | Управление чатами и получение информации об участниках/админах (C++ ABI 3). |
| **[chatcopy](src/chatcopy.cpp)** | `Native .so` | `v1.7.1` | `.chatcopy`, `.ccwatch`, `.cchelp`, `.ccpanel`, `.ccclear`, `.stopchatcopy`, `.ccstop` | ChatCopy (порт @SenkoGuardianModules) — копирование чатов/каналов с поддержкой топиков (форумов), фото, видео, документов, диапазонов ID, FloodWait, живой слежки (.ccwatch) и панели (.ccpanel). |
| **[chatguard](src/chatguard.cpp)** | `Native .so` | `v1.0.1` | `.asall`, `.astoggle`, `.asadd`, `.asdel`, `.aslist`, `.aspack`, `.aspackdel`, `.aspacklist` | Защита чатов и ЛС от спама, ссылок, стикерпаков и запрещённых слов (порт ChatGuard by @KaguraReMM). |
| **[checkers](src/checkers.c)** | `Native .so` | `v2.3.0` | `.checkers`, `.шашки`, `.checkersend` | Русские шашки: полноценный PvP между любыми игроками, свободный выбор белых/чёрных, серии ударов и дамки |
| **[chess](src/chess.c)** | `Native .so` | `v1.1.0` | `.chess`, `.шахматы`, `.chessend`, `.chesshelp` | Шахматы PvP на кнопках: рокировка, en passant, превращение, мат, ничьи и реванш |
| **[colorpick](src/colorpick.cpp)** | `Native .so` | `v1.0.1` | `.colorpick` | Извлечение 3 доминирующих цветов из картинки с PNG-плашками и Rich-кнопками копирования (by @pixelazer_modules). |
| **[compliments](src/compliments.cpp)** | `Native .so` | `v4.0.1` | `.ilike`, `.cmp` | Инлайн-комплименты для девушек с защитой от флуда и управлением списком (by @Scp079Modules). |
| **[copymessage](src/copymessage.c)** | `Native .so` | `v1.4.0` | `.copy`, `.hcopy` | Копирование сообщений и медиа из защищенных чатов в Избранное |
| **[datereg](src/datereg.cpp)** | `Native .so` | `v1.0.0` | `.datereg` | Определение примерной даты регистрации и возраста аккаунта Telegram (by kote). |
| **[dcdl](src/dcdl.cpp)** | `Native .so` | `v1.0.1` | `.dcdl` | Deubaso Composifity — загрузчик видео с Strip2, AnalMedia, Rule34Video, XGroovy и PornoBomba с инлайн-панелью и историей. |
| **[delme](src/delme.cpp)** | `Native .so` | `v1.1.1` | `.delme`, `.delmenow` | Удаляет все сообщения от вас в текущем чате (порт KeyZenD). |
| **[dep](src/dep.cpp)** | `Native .so` | `v1.1.0` | `.депаю`, `.dep` | Лудомания: Депни всё, квартиру, яхту, своё достоинство (C++ ABI 3). |
| **[discordo](src/discordo.cpp)** | `Native .so` | `v1.0.1` | `.dsnow`, `.dsguide` | Показывает вашу активность в Discord через Lanyard API с генерацией PNG-баннера (порт discordo.py). C++ ABI 3. |
| **[doom](src/doom.cpp)** | `Native .so` | `v1.0.0` | `.doom`, `.hdoom` | Интерактивная псевдо-3D игра DOOM в Telegram (by kote). |
| **[dox](src/dox.cpp)** | `Native .so` | `v1.1.2` | `.setdoxbot`, `.dox` | Интеграция с Dox-ботами: автовыбор Telegram и поиск номера (C++ ABI 3). |
| **[file_creator](src/file_creator.cpp)** | `Native .so` | `v1.0.1` | `.cfile`, `.done` | Создаёт файл любого формата из одного или нескольких сообщений (порт File-creator.py). C++ ABI 3. |
| **[financemod](src/financemod.cpp)** | `Native .so` | `v1.0.1` | `.valute`, `.crypto` | Курсы валют ЦБ РФ и криптовалют CoinLore (by kote). |
| **[fonts](src/fonts.cpp)** | `Native .so` | `v1.2.3` | `.font`, `.fonts`, `.autofont` | 30 Unicode-шрифтов (22 для русского: Small Caps, старославянский, мягкий, сердечки, рамки, квадраты, кружки, глюк и др.), выбор кнопками и интерактивный .autofont. |
| **[freegpt](src/freegpt.cpp)** | `Native .so` | `v1.3.1` | `.gf`, `.gfi` | Бесплатный ChatGPT и генерация изображений Flux БЕЗ API и БЕЗ ботов (by kote). |
| **[fucksnoschat](src/fucksnoschat.cpp)** | `Native .so` | `v5.0.1` | `.fucks`, `.fuckslimit`, `.fucksdecay`, `.fuckschats`, `.fucksstats`, `.fucksreset`, `.fucksunban` | Защита чатов от сноса (массовых банов/киков и бот-рейдов) с индивидуальными лимитами для чатов и .fucksunban. |
| **[gemini](src/gemini)** | `Native .so` | `v2.2.2` | `.g`, `.gclear`, `.gmem`, `.gkey`, `.gmodel`, `.gmodels` … (14 команд) | Google Gemini API (v2.2): прямые запросы через OpenSSL, SOCKS5/HTTP/HTTPS-зеркало, Google Search grounding, мультимодальный reply, проверка доступности моделей (.gmodels check), память и статистика. Автор: Kote. |
| **[gift_stats](src/gift_stats.cpp)** | `Native .so` | `v1.0.1` | `.giftstat` | Анализирует подарки в профиле, считает стоимость NFT и баланс Stars (порт GiftStats.py). Host 112+, C++ ABI 3. |
| **[giftgif](src/giftgif.cpp)** | `Native .so` | `v1.0.3` | `.gif`, `.gifttext`, `.gifhelp` | Подарок Telegram в анимированную карточку MP4/GIF с фоном, узором и текстом (rlottie + NDK H.264, by Kote). |
| **[giveaways](src/giveaways.cpp)** | `Native .so` | `v2.0.1` | `.gw`, `.gwst`, `.gwstats`, `.gwscan` | Автоматическое участие в Telegram-розыгрышах (Premium & Stars) с отпиской от спонсоров. |
| **[godchat](src/godchat.cpp)** | `Native .so` | `v1.1.2` | `.ban`, `.unban`, `.kick`, `.mute`, `.unmute`, `.dmute` … (24 команд) | Модерация, banchat/panic, заявки (req), tkick, делит-мут, гбан, экспорт сообщений в TXT, стражи чата и цитаты (порт GodChat.py). Host 112+, C++ ABI 3. |
| **[hangman](src/hangman.cpp)** | `Native .so` | `v1.0.0` | `.hangman`, `.hm`, `.виселица`, `.oleg` | Игра «Виселица» (полностью автономная, без внешних репо: 160+ русских и 70+ английских слов, 11 стадий и статистика). |
| **[hookusername](src/hookusername.cpp)** | `Native .so` | `v1.0.1` | `.uz` | Проверка и мгновенный захват Telegram-юзернеймов с проверкой Fragment.com (by Kote). |
| **[id](src/id.cpp)** | `Native .so` | `v1.1.1` | `.ай`, `.id` | Показывает ID, юзернейм и ссылку на пользователя (C++ ABI 3). |
| **[idprem](src/idprem.cpp)** | `Native .so` | `v1.1.1` | `.idprem` | Утилита для получения ID премиум-эмодзи из сообщений (C++ ABI 3). |
| **[inviter](src/inviter.cpp)** | `Native .so` | `v1.1.1` | `.invite`, `.inviter`, `.invsetmsg`, `.invstatus`, `.invcfg`, `.invclear`, `.invstop` | Массовая рассылка и инвайтинг с поддержкой твинков и фильтров (C++ ABI 3). |
| **[invoice](src/invoice.cpp)** | `Native .so` | `v1.0.2` | `.invoice` | Инвойсы на звёзды Telegram Stars через своего бота (порт Invoice.py). C++ ABI 3. |
| **[iris](src/iris.cpp)** | `Native .so` | `v2.0.2` | `.iris`, `.irf`, `.irchat`, `.irfarm`, `.irbag`, `.irlogs`, `.irreset` | Помощник и реальная авто-ферма Iris (отправка «Фарма» каждые 4 часа по таймеру, парсинг кулдауна и коинов). |
| **[irisrel](src/irisrel.cpp)** | `Native .so` | `v1.2.3` | `.irrel`, `.irisrel`, `.stopirrel` | IrisRel — асинхронный авто-трекер отношений в Iris (@iris_cm_bot + запасной клон @iris_moon_bot). Подтягивает все отношения через .irrel add all («мои отн»), выполняет доступные бесплатные (✅) действия и ждёт их завершения по таймеру. |
| **[kodel](src/kodel.cpp)** | `Native .so` | `v1.1.1` | `.d`, `.del`, `.kodel` | Быстрое удаление сообщений командой .d (по ответу или по количеству). |
| **[kotetime](src/kotetime.cpp)** | `Native .so` | `v1.0.0` | `.kotetime`, `.ktime`, `.alltime`, `.kotetimereset` | KoteTime (порт HerokuTime by @SunnexGB) — считает общее время использования Kotogram с момента установки и поддерживает плейсхолдеры {alltime} / {kotetime}. |
| **[kotserv](src/kotserv.cpp)** | `Native .so` | `v2.1.1` | `.serv`, `.kscfg` | Информация о сервере, нагрузке CPU/RAM и ОС с инлайн-кнопками (C++ ABI 3). |
| **[lastmsg](src/lastmsg.cpp)** | `Native .so` | `v1.1.1` | `.lastmsg`, `.stoplastmsg` | Проверка давности последнего сообщения пользователей в группе (в т.ч. по ссылке или ID чата). |
| **[link_manager](src/link_manager.cpp)** | `Native .so` | `v2.6.0` | `.lset`, `.linkset`, `.ltpl`, `.linktpl`, `.link`, `.linkreset`, `.linkhelp`, `.lhelp` | Модуль для выдачи ссылок на чаты. Управление категориями, шаблонами сообщений, лимитами переходов и сроками ссылок. |
| **[mafia_multitool](src/mafia_multitool.cpp)** | `Native .so` | `v1.4.9` | `.mset`, `.mdelay`, `.mhuman`, `.msettings`, `.mfreeze`, `.mcombat` … (27 команд) | Мафия Мульти-Тул — боевой комбайн для мафиозных ботов (Combat, TrueMafia, Baku, Koto, Mafioso). |
| **[mafia_triggers](src/mafia_triggers.cpp)** | `Native .so` | `v2.3.1` | `.wtr`, `.mtr`, `.mtrcfg`, `.mtrtime`, `.mtrreason`, `.mtrleave`, `.mtrsettings` | Триггеры для Мафии: авто-наказание (Warn/Mute) за AFK и лив с выбором времени и правил (C++ ABI 3). |
| **[mass_notifier](src/mass_notifier.cpp)** | `Native .so` | `v1.1.0` | `.lsall` | Модуль для рассылки сообщений участникам чата в ЛС (C++ ABI 3). |
| **[mat_analyzer](src/mat_analyzer.cpp)** | `Native .so` | `v1.0.6` | `.mats` | Анализирует маты в чате за последние 10к сообщений (порт MatAnalyzer.py) (C++ ABI 3). |
| **[match3](src/match3.cpp)** | `Native .so` | `v1.0.0` | `.m3`, `.match3` | Игра «Три в ряд» (Match-3): сетка 8х8, цветные кружки, система уровней и опыта, подсветка собранных рядов и комбо-каскадов (by kote). |
| **[mazegame](src/mazegame.cpp)** | `Native .so` | `v5.1.1` | `.maze`, `.mg`, `.mazegame`, `.лабиринт`, `.mazestop` | Игра Лабиринт v5.1: спаси лягушку Пепе, огненные ловушки, одиночный режим и кооп на двоих с премиум-эмодзи. |
| **[mellstroyvoice](src/mellstroyvoice.cpp)** | `Native .so` | `v1.1.1` | `.mellstroy`, `.банан`, `.быстрее`, `.ааа`, `.амамам`, `.бембембем` … (46 команд) | 45 аудиофраз и звуковых эффектов Мелстроя (by kote). |
| **[moderation](src/moderation.cpp)** | `Native .so` | `v1.2.0` | `.ban`, `.unban`, `.kick`, `.mute`, `.unmute`, `.warn` … (14 команд) | Мощный модуль для администрирования чатов (бан, мут, варны, gameban, gban/gkick). |
| **[moomod](src/moomod.cpp)** | `Native .so` | `v1.4.1` | `.лес`, `.таск`, `.крафт`, `.мун`, `.мукри`, `.мукр`, `.бб`, `.мудон` | Взаимодействие с игрой @moolokobot (MooBot) (C++ ABI 3). |
| **[music](src/music.cpp)** | `Native .so` | `v3.1.0` | `.mus`, `.musconfig` | Музыкальный плеер: поиск трека через Telegram-ботов (C++ ABI 3). |
| **[mute_ls](src/mute_ls.cpp)** | `Native .so` | `v1.0.5` | `.mutels`, `.unmutels`, `.mutelsstatus`, `.mutelslist` | Мут собеседника в ЛС: автоматически удаляет все входящие сообщения от замьюченных пользователей с таймером и уведомлениями (by Kote). |
| **[nekospy](src/nekospy.cpp)** | `Native .so` | `v1.2.3` | `.spymode`, `.spytwins`, `.spyinfo`, `.spy`, `.spybl`, `.spyblclear`, `.spywl`, `.spywlclear` | Слежка за удалёнными и изменёнными сообщениями, сохранение фото и одноразок (основа + твинки) с интерактивной панелью (by kote). |
| **[nft_info](src/nft_info.cpp)** | `Native .so` | `v1.2.1` | `.nft`, `.stargift` | Поиск владельца и атрибутов Telegram NFT подарка по ссылке (t.me/nft/...). |
| **[omni](src/omni.cpp)** | `Native .so` | `v1.0.0` | `.omni`, `.dl` | Универсальный загрузчик видео и аудио OmniLoad (by kote). |
| **[onitama](src/onitama.cpp)** | `Native .so` | `v1.0.1` | `.ot`, `.othelp` | Onitama — дуэльная стратегия 5×5 с 16 картами ходов и инлайн-полем. |
| **[petpet](src/petpet.cpp)** | `Native .so` | `v1.0.0` | `.petpet`, `.петпет` | Создаёт petpet GIF (рука гладит аватарку, фото, стикер WebP/.tgs или картинку по URL, by Kote). |
| **[photometa](src/photometa.cpp)** | `Native .so` | `v1.0.1` | `.photometa` | Извлечение метаданных фото и файлов (EXIF, GPS, PNG-чанки, XMP) с Rich-таблицами (by @pixelazer_modules). |
| **[picme](src/picme.cpp)** | `Native .so` | `v1.0.1` | `.picme` | Кринж-модуль «Режим пикми»: добавляет милые эмодзи и восклицания к вашим сообщениям (сохраняет кастомные эмодзи) (by kote). |
| **[pinterest_dl](src/pinterest_dl.cpp)** | `Native .so` | `v1.1.0` | `.pin`, `.pindl`, `.pinterest` | Скачивает медиа из Pinterest (видео, GIF, звук, фото) с инлайн-меню. |
| **[pmbl](src/pmbl.cpp)** | `Native .so` | `v0.3.1` | `.pmbl`, `.pmblstatus`, `.allowpm`, `.denypm`, `.pmlist`, `.pmblsett`, `.pmblcfg`, `.pmbanlast` | PMBL: защита ЛС, доверие контактам и переписке, блокировка, жалобы и очистка истории. |
| **[poll](src/poll.cpp)** | `Native .so` | `v3.5.3` | `.poll`, `.pollcfg`, `.pollscan`, `.polltag` | Мощный модуль для работы с опросами (C++ ABI 3). |
| **[profile_manager](src/profile_manager.cpp)** | `Native .so` | `v1.3.0` | `.name`, `.sname`, `.lname`, `.dname`, `.namelist`, `.setava`, `.delava` | Управление профилем (имя, аватар, история имён) (C++ ABI 3). |
| **[quotes](src/quotes.cpp)** | `Native .so` | `v1.2.1` | `.q`, `.fq`, `.qcfg` | Создание стикеров-цитат и фейк-цитат из сообщений Telegram через сервис Quotes API. C++ ABI 3. |
| **[randomanimepic](src/randomanimepic.cpp)** | `Native .so` | `v1.1.1` | `.rapic`, `.racategories` | Случайные аниме-картинки и категории через NekosAPI v4 (by kote). |
| **[reactionstats](src/reactionstats.cpp)** | `Native .so` | `v1.4.1` | `.rstats` | Статистика реакций в чате: топ эмодзи, получатели, реакторы, лучшие сообщения и PNG-карточка (by @Scp079Modules). |
| **[rp](src/rp.cpp)** | `Native .so` | `v3.1.2` | `.rp`, `.addrp`, `.delrp`, `.rplist`, `.setrpnick`, `.delrpnick` … (13 команд) | Role-Play: xD0xBAxD0xB0xD1x81xD1x82xD0xBExD0xBCxD0xBDxD1x8BxD0xB5 RP-xD0xBAxD0xBExD0xBCxD0xB0xD0xBDxD0xB4xD1x8B xD1x81 xD0xBFxD1x80xD0xB5xD0xBCxD0xB8xD1x83xD0xBC-xD1x8DxD0xBCxD0xBExD0xB4xD0xB7xD0xB8, RP-xD0xBDxD0xB8xD0xBAxD0xB8, xD0xB4xD0xBExD1x81xD1x82xD1x83xD0xBF xD0xB8 xD1x81xD0xBExD0xB7xD0xB4xD0xB0xD1x82xD0xB5xD0xBBxD0xB8 (C++ ABI 3). |
| **[rule34](src/rule34.cpp)** | `Native .so` | `v1.0.1` | `.r34` | Поиск артов и картинок на Rule34 (by kote). |
| **[rule34_searcher](src/rule34_searcher.cpp)** | `Native .so` | `v1.0.1` | `.r34`, `.danbooru` | Поиск артов и картинок на Rule34 и Danbooru (by kote). |
| **[schedule](src/schedule.cpp)** | `Native .so` | `v1.0.1` | `.sched`, `.today`, `.tomorrow`, `.week`, `.schedadd`, `.scheddel` … (12 команд) | Расписание уроков/пар с настройкой звонков и импортом SchoolTools JSON (by @pixelazer_modules). |
| **[scrapper](src/scrapper.cpp)** | `Native .so` | `v1.2.1` | `.scrap`, `.scrapper`, `.scrapcfg`, `.stopscrap`, `.killscrap` | Сбор участников и активности чатов в файл с поддержкой твинков (C++ ABI 3). |
| **[spam_ban](src/spam_ban.cpp)** | `Native .so` | `v1.7.0` | `.spamtwins`, `.spamban` | Мощный Спам-Репорт + Блок. Поддержка аргументов (@user) (C++ ABI 3). |
| **[spammer](src/spammer.cpp)** | `Native .so` | `v1.4.0` | `.spam`, `.stopspam`, `.stop`, `.sstop` | Быстрый спам сообщениями с поддержкой разметки, цитат, премиум-эмодзи, остановкой (.stop) и настройкой количества сообщений (до 10000). C++ ABI 3. |
| **[spotisaver](src/spotisaver.cpp)** | `Native .so` | `v1.0.0` | `.spotsave`, `.spoti` | Загрузка информации, обложек и подготовка к скачиванию треков из Spotify (by kote). |
| **[stags](src/stags.cpp)** | `Native .so` | `v2.10.1` | `.stags`, `.stconfig`, `.sttwins` | Модуль Silent Tags (Тихие теги): перехват упоминаний и закреплений с отправкой логов и поддержкой твинков (C++ ABI 3). |
| **[steamdeals](src/steamdeals.cpp)** | `Native .so` | `v1.0.1` | `.steamdeals`, `.steamcfg` | Поиск игр и актуальных скидок Steam с региональными ценами и Rich-таблицами (by @pixelazer_modules). |
| **[sysinfo](src/sysinfo.cpp)** | `Native .so` | `v1.2.1` | `.sys`, `.sysinfo`, `.neofetch` | Метрики устройства и хоста; Android TrafficStats и явная доступность данных. |
| **[tagcleaner](src/tagcleaner.cpp)** | `Native .so` | `v1.0.0` | `.tags`, `.cleartags`, `.settag`, `.deltag` | Сканирование и очистка белых меток (тегов) обычных участников в группах |
| **[tagger](src/tagger.cpp)** | `Native .so` | `v3.5.4` | `.tagdebug`, `.taglog`, `.tag`, `.itag`, `.etag`, `.stoptag` … (16 команд) | Продвинутый теггер участников чата с вайтлистами, кастомными никами и инлайн-панелью (C++ ABI 3). |
| **[top](src/top.cpp)** | `Native .so` | `v2.0.1` | `.top`, `.chatcfg`, `.topcfg`, `.blockuser`, `.unblockuser`, `.blocklist` | Топ активности в чате с инлайн-настройками (.topcfg/.chatcfg), фильтрами, периодами времени, блоклистом и графиком (by @Scp079Modules). |
| **[tt_dl](src/tt_dl.cpp)** | `Native .so` | `v1.7.2` | `.tt` | Скачивание видео из TikTok (видео, гифки, фото-альбомы). C++ ABI 3. |
| **[twinonline](src/twinonline.cpp)** | `Native .so` | `v1.0.1` | `.tonline`, `.twonline`, `.stoptonline` | TwinOnline — асинхронный «вечный онлайн» для твинков и основы (account.updateStatus каждые 4 мин), а при отключении автоматически переводит в «был(а) недавно» (account.setPrivacy DisallowAll + offline=true). |
| **[twinreact](src/twinreact.cpp)** | `Native .so` | `v1.0.0` | `.treact`, `.boostreact`, `.treactclear` | Накрутка реакций (обычных и Premium) на посты в каналах и чатах со всех подключённых твинков. |
| **[twinsync](src/twinsync.cpp)** | `Native .so` | `v1.0.2` | `.tsay`, `.twrite`, `.tlike`, `.twait`, `.tfollow`, `.twaitstop` | Синхронное управление твинками: .tsay (сообщения/реплаи), .tlike (реакции) и .twait (5-мин режим «Жди меня» для копирования даже Premium-реакций без према). |
| **[usermanage](src/usermanage.cpp)** | `Native .so` | `v1.1.0` | `.block`, `.unblock`, `.blocklist`, `.ct`, `.mct`, `.rct` | Управление пользователями и контактами (C++ ABI 3). |
| **[virustotalchecker](src/virustotalchecker.cpp)** | `Native .so` | `v1.0.2` | `.vtcheck`, `.vt`, `.chash`, `.vtstatus`, `.vthelp` | Проверка файлов, хэшей и ссылок через VirusTotal (by kote). |
| **[VoiceToText](src/voicetotext.cpp)** | `Native .so` | `v1.0.1` | `.v2t`, `.v2tauto` | Преобразование голосовых сообщений и кружков в текст (by kote). |
| **[weather](src/weather.cpp)** | `Native .so` | `v1.2.1` | `.weather`, `.w`, `.forecast`, `.fc` | Текущая погода и прогноз наперёд через wttr.in и Open-Meteo (C++ ABI 3). |
| **[webshot](src/webshot.cpp)** | `Native .so` | `v1.0.1` | `.ws` | Делает скриншоты сайтов по ссылке или реплаю с поддержкой мобильного вида и полной страницы (by @Scp079Modules). |
| **[whatbeatsrock](src/whatbeatsrock.cpp)** | `Native .so` | `v1.1.0` | `.wbr` | WhatBeatsRock — бесконечные камень-ножницы-бумага с ИИ (whatbeatsrock.com), реплай-ходы, рекорд и автоперевод. |
| **[whois](src/whois.cpp)** | `Native .so` | `v1.2.2` | `.whois`, `.whoischat`, `.chatanalysis`, `.chatinfo` | Подробная информация о пользователях и глубокий анализ чатов (C++ ABI 3). |
| **[wikisearch](src/wikisearch.cpp)** | `Native .so` | `v1.0.1` | `.wiki`, `.wikiclear`, `.wikicache` | Быстрый поиск статей на Wikipedia с миниатюрами и LRU+TTL-кэшем (by kote). |
| **[wisp](src/wisp.cpp)** | `Native .so` | `v1.0.5` | `.wisp`, `.wispcfg` | Секретные сообщения с одноразовым прочтением и защитой для получателя. |
| **[wordle](src/wordle.cpp)** | `Native .so` | `v1.3.4` | `.wordle`, `.w`, `.word`, `.wset`, `.wordleset`, `.guess` … (11 команд) | Игра 'Отгадай слово' (Wordle): цветные инлайн-кнопки, лобби, защита соперника, подсказки, настраиваемые попытки (by kote). |
| **[youtube_loader](src/youtube_loader.cpp)** | `Native .so` | `v1.0.0` | `.dlvideo`, `.dlv`, `.dvlist`, `.dlstop` | Загрузчик информации, обложек и ссылок на скачивание видео с YouTube (by kote). |

## 🛠 Подробности модулей

### ♟️ Шашки (`checkers.so`)
* **Полноценный PvP между любыми игроками**: запустить партию может любой участник в группе, бот выступает арбитром доски.
* **Выбор стороны**: интерактивное лобби с кнопками выбора цвета. Любой игрок может играть как за белых, так и за чёрных.
* **Серии ударов в 1 клик**: движок рассчитывает всю цепочку обязательных взятий — не нужно нажимать каждый промежуточный прыжок по отдельности.
* **Правила**:
  * Простые шашки бьют назад.
  * Дамки перемещаются и бьют по всей диагонали.
  * Обязательный бой.
  * Пат (если у игрока нет доступных ходов, ему засчитывается поражение).
* **Управление партией**: кнопки согласия на ничью (`🤝 Ничья`), сдачи (`🏳 Сдаться`) и реванша (`🔄 Реванш`).

### 📥 Копирование сообщений (`copymessage.so`)
* Обход запрета на пересылку контента в каналах и закрытых группах (`noforwards`).
* Сохраняет точное форматирование текста, ссылки и кастомные эмодзи.
* Скачивает и пересылает прикрепленные медиафайлы.
* `.hcopy` моментально удаляет команду юзербота, не оставляя следов в исходном чате.

### 🎵 Музыкальный плеер (`music.so`)
* **Поиск и отправка через ботов Telegram (`.mus <запрос>`)**: мгновенная отправка трека напрямую через серверы Telegram без скачивания на память телефона (@lybot → @vkmusic_bot).
* **Управление**: `.musconfig` (статус и конфигурация).

### 🎭 Ролевые команды (`rp.so`)
* **Нативный Role-Play модуль** со встроенной базой из 22 популярных действий (`.обнять`, `.поцеловать`, `.кусь`, `.ударить`, `.погладить`, `.прижать`, `.укусить`, `.похвалить` и др.).
* **Гибкое создание команд (`.addrp`)**: добавление кастомных действий с алиасами и эмодзи (`.addrp кус|кусить|сделать кусь`).
* **Система РП-ников (`.setrpnick`)**: привязка локальных (для чата) или глобальных (`-g`) ников пользователям, отображаемых при выполнении действий.
* **Контроль доступа (`.rp access` / `.addrpcreator`)**: разграничение прав в беседах (все участники, только доверенные, только создатели).
* **Кастомные эмодзи (`.setrpemoji`)**: поддержка статичных и Telegram Premium кастомных эмодзи для каждого действия.

---

## 👨‍💻 Разработчикам модулей

Все нативные C и C++ модули разрабатываются на базе **Kote Module SDK v0.4.17 (ABI 3, Host 128)**:
* 🧰 **[Скачать Kote Module SDK Kit (GitHub)](https://raw.githubusercontent.com/AresUser1/LoaderKote/main/dist/kote-module-sdk.zip)** • **[Зеркало GitFlic (RuGit)](https://gitflic.ru/project/koteyka/koteloader/blob/raw?file=dist/kote-module-sdk.zip)** — официальный архив со всеми инструментами сборки, заголовочными файлами `module_abi.h` / `koto_services.hpp`, скриптами `build.bat` / `build.sh` / `CMakeLists.txt` и документацией `HOST_SERVICES.md` / `LUA_GUIDE.md`.
* **Сборка под Android**: NDK Clang под `arm64-v8a` (или под локальный Linux через `./build.sh --host`).
* **Инлайн-кнопки и колбэки**: универсальная поддержка интерактивных игр и кнопочных меню через `api->c_button()`, `on_callback`, `api->cb_answer()` и `api->c_edit_message()`.
* **Готовый шаблон**: используйте `src/my_module.c` из архива SDK для быстрого старта.

---

## 📄 Лицензия

Все модули в данном репозитории распространяются под свободной лицензией [MIT](LICENSE).

## Разработка и GitHub Actions

Тесты перед push, Android-сборки, SDK, Artifacts и ручная подготовка релизов: [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md).

## Обновление для Kotogram 0.3.40

Проверены все 32 нативных исходника и выполнена NDK-сборка под arm64-v8a / API 26.
Исправлено определение типа чата в administration, moderation, mass_notifier,
banall, RP, Silent Tags, AFK, autoresponder и spam_ban. Обновлённые варианты
используют API ядра **60+**; совместимость указана и в `.so`, и в каталоге.

Шахматы используют обычные Unicode-фигуры. Counter и демонстрационные модули
в каталог не входят. Каталог содержит реальные размеры и SHA-256 бинарников.

`spam_ban` использует настоящий запрос жалобы Telegram и блокировку пользователя.
Отправка `/start` пользователю удалена. Репорт с нескольких твинков не объявляется
рабочим: текущая версия выполняет действие выбранным аккаунтом.

Проверки включают реальные загрузку ABI/реестр, сериализацию MTProto, правила
шахмат, положительные ID групп, пустой кеш и отложенный вывод результатов.
Это офлайн-проверки: действия с участниками реального Telegram-чата не выполнялись.

CI использует публичный снимок SDK в `sdk/`; доступ к приватным исходникам
Kotogram для сборки `.so` не нужен. Полная интеграция запускается в приватном CI ядра.

### BanAll 1.0.2

`banall` и `kickall` показывают число полученных участников, точные ID и причины
пропуска: текущий аккаунт, администратор/владелец, некорректная или повторная
запись. Администраторы вне полученного списка не увеличивают счётчик пропусков.
При неполном списке это указано явно; недавно вступившие могут отсутствовать
в минутном кеше ядра. Нулевое число запросов не сопровождается сообщением об успехе.
Версия указана и в Android `.so`, и в каталоге; достаточно ядра 60, новый APK не нужен.

### Авточтение и выход из чата: ядро 62+

`auto_manager` 1.2.4 поддерживает исключения: `.autread on`, затем в нужной
группе `.autread off this`. `.autreadlist` показывает режим и исключения.
Можно указать ID: `.autread off -1002486593427`; для обычной группы —
`.autread off -5422122659`. Повторное `.autread on this` снимает исключение.
Глобальное `.autread off` отключает чтение основного аккаунта во всех чатах.
Старый список включённых чатов сохраняет совместимость.

`chat` 1.0.6 действительно выходит по `.kickme`, используя поддержку выхода
текущего аккаунта в ядре 61. Для auto_manager 1.2.4 сначала установите APK 0.3.44 / 64.

В 1.2.2 исправлен флаг `KOTO_MOD_TWINS`, без которого Android-ядро
не запускало watcher на твинке. `.amtwins` показывает ID и режим каждого
добавленного аккаунта. Включение: `.amtwins on 1877549535`, выключение:
`.amtwins off 1877549535`. Кнопки остаются дополнительным способом управления.
Режим применяется к новым входящим сообщениям активного подключённого твина.
Глобальный режим основного аккаунта не включает отключённого твина;
исключения чатов действуют на оба режима. Ограничения доступа модулей
для твина продолжают проверяться ядром.

В AutoManager 1.2.4 команды и кнопки обрабатывает только основной аккаунт.
Твинки молча читают входящие сообщения согласно сохранённому режиму и
исключениям; они не отправляют ответы, не редактируют сообщения и не меняют
настройки по командам AutoManager. APK 0.3.42 / ядро 62 уже подходит.

### Sysinfo 1.1.0: метрики Android и доступность

Требуется APK 0.3.43 / ядро 63. Трафик приложения берётся из Android
TrafficStats для UID приложения с загрузки устройства; RSS, число потоков,
PID и CPU-время — у процесса хоста, включая вызовы из песочницы.

Недоступные счётчики показаны как «недоступно». Настоящий ноль сохраняется.
Load Average не превращается в процент загрузки CPU; процент выводится
только при успешном замере /proc/stat. На прошивках с закрытыми /proc/stat
и /proc/loadavg эти общесистемные показатели недоступны без дополнительных
прав. Другие показатели продолжают выводиться.

RAM различает свободную и доступную память, приблизительная доступность
помечена как оценка. Накопитель показывает свободное место для приложения
и резерв файловой системы отдельно. Единицы — МиБ и ГиБ.

В AutoManager 1.2.4 (ядро 64) включена сверка серверных непрочитанных
диалогов каждые 30 секунд: основной список, архив, следующие страницы и
упоминания без обычных непрочитанных сообщений. Пропуски восстанавливаются
без нового сообщения. Исключённые чаты и выключенные твинки не читаются.
Команды и кнопки по-прежнему обрабатывает только основа.
Сначала обновите APK до 0.3.44, затем AutoManager до 1.2.4.

Silent Tags 2.9.8 исправляет чтение длинных ответов API без выхода за буфер,
сопоставление username без учёта регистра и с проверкой границ, точное
распознавание аккаунтов и JSON, исключения чатов и обрезку UTF-8 в логах.
Лог основы ставится перед запросами чтения, чтобы ошибка чтения не отменила
уведомление. Уведомления и логи включённых твинков сохраняются согласно
настройкам stags; режимы off/semi/all остаются отдельными от AutoManager.
Новая сборка APK для этой правки не нужна.
Набор run_stags.sh проверяет настоящий .so через ABI; KOTO_SANITIZE=1
добавляет AddressSanitizer и UBSan.
