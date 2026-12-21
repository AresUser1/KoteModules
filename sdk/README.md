# Kote Module SDK 0.4.16 (Host versionCode 127)

Официальный набор инструментов для разработки нативных (C/C++) и Lua-модулей юзербота KoteLoader / Kotogram.

* **Целевая версия хоста:** `versionCode 127` (Kotogram / KoteLoader v0.4.30+)
* **Архитектуры:** `arm64-v8a` (64-бит, **16 KB page-size ready**) и `armeabi-v7a` (32-бит)
* **Минимальный Android:** API 26+ (Android 8.0+), полная совместимость с **Android 15 / 16 / 17+ (16 KB страницы памяти)**
* **Стандарты:** C11 / C++20, Module ABI 3
* **Мультиязычность:** Полная поддержка русского и английского языков (RU / EN)
* **Руководство по 32-битным модулям:** [GUIDE_32BIT.md](GUIDE_32BIT.md)
* **Руководство по сервисам хоста (127+):** [HOST_SERVICES.md](HOST_SERVICES.md)
* **Руководство по Lua-модулям (v0.4.30):** [LUA_GUIDE.md](LUA_GUIDE.md)

---

## 🚀 Что нового в SDK 0.4.16 (Host 127 / KoteLoader v0.4.30)

1. 📝 **Улучшенный `c_markdown` (подсветка кода и заголовки):**
   - Внутри блоков кода ```` ```lang ... ``` ```` и инлайн-кода `` `...` `` парсер больше не трогает `\n`, `||`, `**`, `__`, `~~`.
   - Язык после ```` ``` ```` (`cpp`, `python`, `js` и др.) автоматически передаётся в `messageEntityPre.language` (подсветка синтаксиса + кнопка копирования в Telegram).
   - Заголовки `#` / `##` / `###` в начале строки преобразуются в `KOTO_ENT_BOLD`.

2. 📚 **Большие истории чатов и подтопики форумов:**
   - Таймаут `api->get_history_json` в хосте увеличен с `5с` до **`35с`** (автоматическое прохождение `FLOOD_WAIT`).
   - Для сканирования 10 000+ сообщений рекомендуется хост-сервис **`telegram.history.v1`** (`{"peer":"current","limit":100,"offset_id":...,"include_text":true}`) — компактный JSON без переполнения Android Binder и явная передача ошибок `FLOOD_WAIT_N`.
   - `read_mentions` и `read_history` в хосте теперь корректно работают с подтопиками форумов (`top_msg_id` / `messages.readDiscussion`).

3. ⚡ **Экспорт символа и совместимость 16 KB:**
   - При сборке с `-fvisibility=hidden` обязательно помечайте точку входа:
     ```cpp
     extern "C" __attribute__((visibility("default"))) const koto_module* koto_module_register(void);
     ```
   - Начиная с `v0.4.28+` в APK также включена 16 KB-выровненная `libc++_shared.so`, но для новых модулей по-прежнему рекомендуется `-static-libstdc++ -Wl,-z,max-page-size=16384`.

---

## 🚀 Что нового в SDK 0.4.15 (Host 124 / Android 15–17+ 16 KB / Layer 237)

1. 📱 **Обязательная совместимость с Android 15 / 16 / 17+ (16 KB memory page size):**
   - Начиная с Android 15+ (и особенно Android 16/17 на современных устройствах), система требует выравнивания всех ELF `LOAD`-сегментов `.so`-библиотек на **16 КБ (`0x4000`)** и отсутствия динамической зависимости от `libc++_shared.so` (ядро APK собрано со статическим `c++_static`).
   - Все скрипты сборки в SDK (`build.bat`, `build.sh`, `CMakeLists.txt`) обновлены и автоматически передают:
     ```bash
     -static-libstdc++ -Wl,-z,nodelete -Wl,-z,max-page-size=16384
     ```
   - **Проверка своего `.so` перед публикацией (NDK `llvm-readelf`):**
     ```bash
     llvm-readelf -lW my_module.so   # Все LOAD-сегменты должны иметь Align 0x4000
     llvm-readelf -dW my_module.so   # НЕ должно быть NEEDED: libc++_shared.so
     ```
   - Модули, собранные с `0x4000` и `-static-libstdc++`, **полностью обратно совместимы** со старыми 4 KB Android-устройствами (Android 8–14).

2. 🧬 **100% покрытие MTProto Layer 237 (`koto_tl_builders.hpp`) и улучшенный `telegram.tl.invoke.v1`:**
   - В `sdk/include/koto_tl_builders.hpp` добавлены компактные C++20 JSON-билдеры (`koto::tl::peer`, `channel`, `user`, `reaction_*`, `privacy_*`, `emoji_status*`, `stars_amount`, `saved_gift_*`, `inline_btn_*`, `koto::tl::rpc::*`) для вызова любого из **913 RPC-методов по 29 пространствам имён** Layer 237 в 1 строку.
   - В хост-сервисе `telegram.tl.invoke.v1` добавлены рекурсивный авто-резолв `_resolve_peer` / `_resolve_channel` / `_resolve_user` на любой глубине (включая массивы `peers`/`id`/`users`), поддержка `"me"`/`"self"`, `"random_id": "auto"` и автоматическое кэширование `users`/`chats` (`cache_entities`) из любого TL-ответа.
   - В `capabilities` добавлены поля `tl_layer` (`237`), `tl_rpc_count` (`913`) и `tl_namespaces` (`29`).

3. ⚡ **Асинхронность пулов и изолированный кэш твинков:**
   - Увеличены пулы потоков ядра (`command_workers=16`, `module_workers=24`, `read_queue=512`), команды статуса (`*stat`/`*status`) и остановки (`*stop`/`*cancel`) выполняются без блокировки.
   - Каждый твинк использует полностью изолированный кэш `access_hash` с автопрогревом диалогов (`folder=0,1`) при подключении.

---

## 🚀 Что нового в SDK 0.4.14 (Host 122 / MTProto Layer 237)

1. 📡 **MTProto Layer 237, Rich Messages и HTML-виджеты:**
   - Полная поддержка **Rich Messages** (`inputRichMessageHTML`, `inputRichMessageMarkdown`, `inputRichMessage` с `Vector<PageBlock>`) как напрямую от Premium-аккаунта (`telegram.messages.send.v1` / `edit.v1` / `drafts.set.v1`), так и через MTProto инлайн-бота (`telegram.inline.rich.v1` / `rich_edit.v1`, с таблицами и кнопками внутри текста).
   - Новые сервисы: `telegram.rich.get.v1`, `telegram.rich.translate.v1`, `telegram.rich.compose_ai.v1`, `telegram.bot.widget.send.v1` / `edit.v1`, `telegram.bot.settings.v1`.
2. 🧵 **100% поддержка топиков форумов и каналов + `account_id` (твинки):**
   - Полный цикл управления топиками: `telegram.forum.topics_by_id.v1`, `edit_topic.v1` (с авторазделением `title`/`closed`/`hidden`), `delete_topic.v1`, `pin_topic.v1`, `reorder_pinned.v1`, `toggle.v1` (`tabs`/`sidebar`), чтение ленты топика через `telegram.history.v1(topic_id=...)`.
   - 14 новых канальных и реакционных сервисов: `telegram.messages.react.v1`, `paid_react.v1`, `telegram.channel.discussion.v1`, `set_discussion.v1`, `suggested_post.v1`, `paid_price.v1`, `stats.v1`, `settings.v1`, `search_posts.v1`, `export_link.v1`, `send_as.v1`, `boost.v1`, `delete.v1`, `personal_history.v1`.
   - Поддержка `account_id` в `host_call_json` для выполнения любого сервиса от имени твинка, автозачёт просмотров каналов (`increment=true`), асинхронный `ClickButton` без 15-секундных зависаний и мгновенные `stop*`/`cancel*` команды без блокировки на мьютексе.
   - Добавлены 31 C++20 обёртка в `koto_services.hpp` и 35 новых Lua-функций в `koto.*`.

---

## 🚀 Что нового в SDK 0.4.13 (Host 121)

1. 🧩 **Более 60 новых хост-сервисов MTProto и Kotogram (`HOST_SERVICES.md`, `koto_services.hpp`, `Host 121+`):**
   - **Сообщения и медиа:** `telegram.messages.*` (`search`, `search_global`, `get`, `send`, `edit`, `delete`, `forward`, `pin`, `unpin_all`, `typing`, `scheduled`, `translate`, `transcribe`, `views`, `read_receipts`, `replies`), `telegram.media.*` (`download`, `send`, `save_ref`, `send_ref`), `telegram.reactions.list.v1`, `telegram.poll.vote.v1`, `telegram.drafts.set.v1`, `telegram.saved.tags.v1`.
   - **Чаты, форумы, администрирование и папки:** `telegram.chat.*` (`admins`, `admin_log`, `admin_promote`, `ban`, `edit`, `edit_rank`, `boosts`, `invites`, `invite_check`, `common`, `add_user`, `similar`, `set_auto_delete`, `toggle_noforwards`), `telegram.forum.*` (`topics`, `create_topic`), `telegram.folders.list.v1`, `telegram.dialog.manage.v1`.
   - **Профиль, стикеры, сторис и инлайн:** `telegram.peer.resolve.v1`, `telegram.user.photos.v1`, `telegram.contacts.list.v1`, `telegram.blocked.list.v1`, `telegram.stickers.*` (`set`, `search`, `my`), `telegram.stories.list.v1`, `telegram.inline.query.v1`, `telegram.account.*` (`birthday`, `personal_channel`).
   - **Низкоуровневый MTProto и системные сервисы:** `telegram.tl.invoke.v1`, `http.request.v1`, `koto.msg_meta.v1`, `koto.reply_meta.v1`, `koto.chat_full.v1` (с поддержкой `account_id` твинка), `koto.timer.set.v1` / `koto.timer.cancel.v1`, `koto.overlay_bar.v1`.
   - Увеличены лимиты JSON-обмена хост-сервисов: запрос до **128 КиБ**, ответ до **1 МиБ**.

2. 📡 **Расширенные события watcher-хуков (`KOTO_WATCH_*`) и таймеры:**
   - В `module_abi.h` добавлены флаги `KOTO_WATCH_EDITED`, `KOTO_WATCH_DELETED`, `KOTO_WATCH_REACTIONS`, `KOTO_WATCH_SERVICE`, `KOTO_WATCH_RAW`.
   - В Lua 5.4 добавлены хуки `on_edit`, `on_service`, `on_delete`, `on_reaction`, `on_raw`, `on_timer` и функции `koto.host_call` (возвращает Lua-таблицу), `koto.tl_invoke`, `koto.json_encode`/`json_decode`, `koto.http_request`, `koto.timer_set`/`timer_cancel`, `koto.resolve`, `koto.msg_meta`/`reply_meta`, `koto.media_download`, `koto.overlay_*`.

3. ⚡ **Автоматическое быстрое кэширование пользователей и локализация (`koto_utils::is_lang_en`):**
   - `api->user_username` и `api->user_full_json` автоматически используют **stale-while-revalidate** для всех модулей (включая сторонние): данные из кэша возвращаются мгновенно (0 мс), а устаревшие обновляются в фоне.
   - В `koto_utils.hpp` добавлен хелпер `koto_utils::is_lang_en(api, ctx)`.

---

## 🚀 Что нового в SDK 0.4.12 (Host 119)

1. 🖼️ **Новый MTProto хост-сервис скачивания аватарок (`telegram.peer.avatar.v1`, `Host 119+`):**
   - Скачивает аватарку пользователя, чата или канала (по `@username`, `user_id`, `chat_id` или текущему диалогу) в указанный `out_path` с автоматическим фоллбэком на миниатюру.
   - В `koto_services.hpp` добавлены C++20 обёртки `peer_avatar_username`, `peer_avatar_user`, `peer_avatar_chat`; подробнее см. [HOST_SERVICES.md](HOST_SERVICES.md).

2. ✨ **Инлайн-панели, Telegram Premium эмодзи и удаление сообщений в callback:**
   - Кастомные анимированные эмодзи Telegram Premium (`c_emoji` / `[✨](tg://emoji?id=...)`) теперь отображаются сразу при первичной отправке сообщений с инлайн-кнопками.
   - Улучшена маршрутизация callback-токенов (`k<hex>:`): вызов `api->delete_msg(ctx)` / `cb:delete()` в обработчиках кнопок надёжно удаляет исходную инлайн-панель независимо от формата `callback_data`.

3. 🎁 **Подарки Telegram (StarGifts) и нативные GIF:**
   - `Client::get_messages()` и `msg.reply.text` / `api->reply_text()` автоматически распознают сервисные сообщения о подарках Telegram и подставляют название, номер и ссылку `https://t.me/nft/<slug>`.
   - В `Client::send_gif()` добавлена корректная передача нативных метаданных GIF89a и MP4-анимаций.

4. 🌙 **Обновлённый Lua 5.4 рантайм и документация (`LUA_GUIDE.md` v0.4.22, Host 119):**
   - Задокументирована изолированная стандартная среда Lua 5.4 (`base`, `coroutine`, `table`, `string`, `utf8`, `math`, `os.time/date/clock/difftime`), вызовы `koto.host_call_json` / `koto.host_action_json`, обновлены примеры (удалены устаревшие вызовы `os.remove`) и таблица `min_host_version`.

---

## 🚀 Что нового в SDK 0.4.11 (Host 118)

1. 🎙️ **Новые флаги отправки медиа (`c_send_file` / `c_send_bytes`):**
   - `KOTO_SEND_AS_VOICE` — отправка аудио как нативного голосового сообщения Telegram (voice wave).
   - `KOTO_SEND_AS_PHOTO` — отправка изображений как фото с автоматической хостовой конвертацией `WebP → PNG` через Android `BitmapFactory` (работает начиная с Android 8+).
   - `KOTO_REPLY_TO_TARGET` и `KOTO_NO_REPLY` — точное управление `reply_to` при отправке файлов/байтов (ответ на реплай-сообщение вместо команды).

2. 📢 **Нативные RPC каналов и юзернеймов в `koto_api` (секция 36, `min_host_version >= 118`):**
   - `check_username(ctx, username)` — проверка доступности юзернейма (`account.checkUsername`).
   - `create_channel(ctx, title, about, megagroup, err_buf, err_len)` — создание канала или супергруппы (`channels.createChannel`).
   - `update_channel_username(ctx, chat_id, username, err_buf, err_len)` — привязка публичного юзернейма к каналу (`channels.updateUsername`).
   - `edit_channel_photo(ctx, chat_id, path_or_url, err_buf, err_len)` — установка аватарки канала по локальному пути или HTTP(S) URL (`channels.editPhoto`) с автоматической очисткой сервисного сообщения.

3. 🌐 **Расширенный HTTP-стек (`http_get_ex` + автоопределение кодировки):**
   - Добавлена функция `http_get_ex(ctx, url, headers, buf, buflen)` (поддержана и в `:modsandbox` через `OP_HTTP_GET_EX` с чанковой передачей) и автоматическая поддержка кастомных заголовков в `koto_utils::http_get`.
   - `NativeBridge.httpGet` автоматически определяет `charset` из заголовка `Content-Type` (корректная работа с `windows-1251` и др. кодировками).

---

## 🚀 Что нового в SDK 0.4.10 (Host 114)

1. 📦 **Чанковая передача крупных HTTP-ответов в IPC песочницы (`:modsandbox`):**
   - В `OP_HTTP_GET` и `OP_HTTP_POST` снято ограничение Binder `TransactionTooLargeException`: ответы размером >256 КБ (вплоть до многомегабайтных HTML-страниц) передаются чанками без обрыва.
   - Поддержан лёгкий маркер финального URL при HTTP-редиректах (`<!--KOTO_FINAL_URL:...-->`, до 7 перенаправлений в `NativeBridge`).

2. ⚡ **Приоритетный пул команд/колбэков (`command_workers`) и разгрузка `epoll`:**
   - В хост добавлен отдельный пул `command_workers` (8 потоков), а общий пул `module_workers` увеличен до 12 потоков — команды и inline callback-запросы больше не ждут фоновых обработчиков.
   - Обработка событий удаления сообщений и загрузка входящих медиа вынесены из сетевого цикла `epoll` в неблокирующий фоновый режим.
   - Добавлена изоляция `access_hash` каналов по `user_id` аккаунта и автоматический negative backoff для недоступных чатов.

3. 🌙 **Обновление Lua 5.4 рантайма и документации (`LUA_GUIDE.md` v0.4.20):**
   - Расширена документация по инлайн-кнопкам, баннерам, обработчику `on_callback` и интерактивному меню настроек `.cfg` (`settings`), обновлены примеры модулей в `examples/`.

---

## 🚀 Что нового в SDK 0.4.9 (Host 113)

1. ⚡ **Универсальный мгновенный сброс действий (Live Action Flush):**
   - Добавлена поддержка немедленного применения и отправки действий (`api->c_edit`, `api->c_reply`, `api->c_send`, `api->delete_msg`, `api->react`) прямо во время выполнения команды модуля, до перехода к долгим синхронным операциям (загрузка медиафайлов, HTTP-запросы к внешним API, обработка данных).
   - Поддерживается как в нативных C/C++ модулях ABI 3 (`native_module.cpp`), так и в скриптовом рантайме Lua 5.4 (`lua_module.cpp`).
   - Позволяет модулям моментально менять текст сообщения на статус выполнения (например, *"⏳ Обработка..."*), гарантируя, что пользователь увидит актуальное состояние без задержек.

2. ✂️ **Автоматическая нормализация и защита от лимита подписей MTProto (Safe Caption Truncation):**
   - В ядро и JNI-мост внедрена защита от RPC-ошибки `400: MEDIA_CAPTION_TOO_LONG` при отправке фото, видео, файлов и альбомов с длинными описаниями из внешних источников.
   - Движок производит строгий подсчёт UTF-16 code units (лимит Telegram 1024 / 1020 символов с многоточием `...`) и автоматически валидирует и корректирует границы сущностей форматирования (`sanitize_message_entities`), полностью исключая сбои отправки.

3. 🔒 **Повышение стабильности многопоточного моста:**
   - Оптимизирована синхронизация между рабочими потоками JNI, хост-сервисом и очередью команд ядра, исключающая взаимные блокировки при старте и перезапуске приложения.

---

## 🚀 Что нового в SDK 0.4.8 (Host 112)

1. 🎁 **Нативные MTProto-сервисы подарков и Telegram Stars:**
   - `telegram.stargifts.saved.v1` (`stargifts_saved`) — список сохранённых подарков пользователя с пагинацией (`payments.getSavedStarGifts`).
   - `telegram.stargift.value.v1` (`stargift_value`) — оценка стоимости коллекционного NFT-подарка (`payments.getUniqueStarGiftValueInfo`).
   - `telegram.stars.summary.v1` (`stars_summary`) — баланс и сводка транзакций Telegram Stars (`payments.getStarsStatus`).
2. 🛡️ **Нативные MTProto-сервисы управления чатом и заявками:**
   - `telegram.chat.default_rights.v1` (`chat_default_rights`) — изменение прав участников по умолчанию (`messages.editChatDefaultBannedRights`).
   - `telegram.chat.slowmode.v1` (`chat_slowmode`) — включение и настройка медленного режима (`channels.toggleSlowMode`).
   - `telegram.join_requests.list.v1` (`join_requests_list`) и `telegram.join_requests.resolve_all.v1` (`join_requests_resolve_all`) — просмотр и массовое одобрение/отклонение заявок на вступление.
   - `telegram.chat.participants.v1` (`chat_participants`) — получение списков участников, ботов и удалённых аккаунтов (`channels.getParticipants` / `messages.getFullChat`).
3. 🔧 **Улучшения `koto_services.hpp` и `HOST_SERVICES.md`:**
   - Добавлены C++20 обёртки для всех 8 новых сервисов Host 112 и обновлена документация.

---

## Структура SDK

- `include/module_abi.h` — Основной заголовочный файл ABI со всеми функциями хоста (`koto_api`, `koto_ctx`), хелперами мультиязычности (`koto_is_lang_en`, `KOTO_TR`).
- `include/koto_utils.hpp`, `koto_file.hpp` — Удобные C++ обёртки для работы со строками, памятью, файлами и локализацией (`koto_utils::tr`, `is_en`).
- `include/nlohmann/json.hpp` — Заголовочная библиотека для работы с JSON.
- `include/koto_services.hpp` — Доступ к хост-сервисам MTProto (Host 110+); подробнее см. [HOST_SERVICES.md](HOST_SERVICES.md).
- `GUIDE_32BIT.md` — Подробное руководство по поддержке 32-битной архитектуры и переносу с 64-бит.
- `src/` — Каталог для исходников вашего нового модуля.
- `examples/native/` — Полный набор готовых примеров нативных модулей (match3, poll, moomod, usermanage, moderation, administration и др.).
- `examples/lua/` — Примеры скриптовых Lua-модулей; см. [LUA_GUIDE.md](LUA_GUIDE.md).
- `build.bat` — Скрипт сборки под Windows (NDK clang).
- `build.sh` — Скрипт сборки под Linux / macOS / WSL.
- `CMakeLists.txt` — Проект для сборки через CMake.

---

## 🌍 Мультиязычность и локализация модулей (RU / EN)

Начиная с версии хоста 0.4.11+, юзербот поддерживает выбор языка интерфейса (`RU` / `EN` / `System Default`). Модули могут легко адаптироваться под выбранный язык пользователя.

### 1. Локализация описаний команд и модуля
В полях `description`, `usage` и описаниях параметров настроек можно указывать локализованные строки с префиксами `[ru]` и `[en]`:
```c
static const koto_module MODULE = {
    KOTO_MODULE_ABI,
    "sample",
    "[ru] Пример модуля на C++ ABI 3. [en] Sample module on C++ ABI 3.",
    "1.0.0",
    24,
    0,
    COMMANDS, sizeof(COMMANDS)/sizeof(COMMANDS[0]),
    ...
};
```
Хост автоматически извлечёт нужную часть строки в зависимости от языка, выбранного в настройках приложения.

### 2. Локализация вывода в чат
Используйте хелперы из `koto_utils.hpp`:
```cpp
#include "koto_utils.hpp"

// Проверка текущего языка:
if (koto_utils::is_en(ctx, api)) {
    api->c_add_text(ctx, "Done successfully!", 0);
} else {
    api->c_add_text(ctx, "Успешно выполнено!", 0);
}

// Или макрос KOTO_TR:
api->c_add_text(ctx, KOTO_TR(ctx, api, "Успешно!", "Success!"), 0);
```

---

## 📦 Быстрый старт сборки собственного модуля

1. Откройте файл `src/sample.cpp` (или скопируйте любой из `examples/native/`).
2. Настройте NDK путь в `build.bat` (Windows) или `build.sh` (Linux/macOS).
3. Запустите сборку:
   ```bash
   ./build.sh
   ```
4. Скомпилированные библиотеки появятся в папке `out/`:
   - `out/android-arm64-v8a/` (64-бит)
   - `out/android-armeabi-v7a/` (32-бит)
5. Отправьте файл `.so` в Избранное Telegram и ответьте на него командой `.install`.
