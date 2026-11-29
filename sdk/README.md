# Kote Module SDK 0.4.12 (Host versionCode 119)

Официальный набор инструментов для разработки нативных (C/C++) и Lua-модулей юзербота KoteLoader / Kotogram.

* **Целевая версия хоста:** `versionCode 119` (Kotogram / KoteLoader v0.4.22+)
* **Архитектуры:** `arm64-v8a` (64-бит) и `armeabi-v7a` (32-бит)
* **Минимальный Android:** API 26+ (Android 8.0+)
* **Стандарты:** C11 / C++20, Module ABI 3
* **Мультиязычность:** Полная поддержка русского и английского языков (RU / EN)
* **Руководство по 32-битным модулям:** [GUIDE_32BIT.md](GUIDE_32BIT.md)
* **Руководство по сервисам хоста (119+):** [HOST_SERVICES.md](HOST_SERVICES.md)
* **Руководство по Lua-модулям (v0.4.22):** [LUA_GUIDE.md](LUA_GUIDE.md)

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
