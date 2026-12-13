# Host Services — Kotogram / KoteLoader (Host versionCode 121)

В KoteLoader и Kotogram архитектура C-ABI 3 расширяется версионируемыми системными сервисами хоста через функции `host_call_json` и `host_action_json` в структуре `koto_api`. Это позволяет модулям вызывать высокоуровневые операции MTProto (сообщения, медиа, форумы, чаты, администрирование, папки, стикеры, сторис, инлайн-запросы, подарки/Stars, произвольные TL-методы, HTTP-клиент, таймеры и оверлей-панель) без изменения бинарного ABI.

* **Текущая версия хоста:** `versionCode 121` (Kotogram / KoteLoader v0.4.24+)
* **Обратная совместимость:** ABI 3 полностью сохранён; старые модули работают без изменений.
* **Gating совместимости:** Указывайте нужный `min_host_version` (`74` — базовые, `110` — каналы/розыгрыши, `111` — NFT-подарки, `112` — Stars/чаты/заявки, `119` — аватарки, `121` — расширенные MTProto-сервисы, `tl.invoke`, таймеры, оверлей-бар, `koto.chat_full.v1`) или проверяйте `api->host_version(ctx) >= 121` в рантайме.
* **Динамическая проверка:** Перед вызовом новых функций проверяйте `koto::services::available(ctx, api, 121)`.

---

## 🛠 Вызов сервисов в C++ и Lua

### В C++ (C++20):
Используйте удобный заголовочный файл `#include "koto_services.hpp"`:

```cpp
#include "module_abi.h"
#include "koto_services.hpp"

// Проверка доступности хост-сервисов
if (koto::services::available(ctx, api, 110)) {
    // Вступление в канал с автоматическим глушением и архивацией
    std::string res = koto::services::channel_join(ctx, api, "https://t.me/durov", true, true);
    
    // Получение информации о розыгрыше Telegram
    std::string gw = koto::services::giveaway_info(ctx, api, chat_id, msg_id);
}
```

### В Lua:
```lua
-- Синхронный запрос данных
local res_json = koto.host_call_json("telegram.channel.join.v1", '{"link":"https://t.me/durov","mute":true}')

-- Асинхронное действие-интент
koto.host_action_json("telegram.channel.leave.v1", '{"channel_id":123456789}')
```

---

## 📖 Формат запросов и ответов

Все методы обмениваются данными в формате JSON.
- **Успех:** `{"schema": 1, "ok": true, ...}`
- **Ошибка:** `{"schema": 1, "ok": false, "error": "код_ошибки"}`
- Ограничение размера запроса: до **128 КиБ** (`service_request_limit`).
- Ограничение размера ответа: до **1 МиБ** (`service_response_limit`).

---

## 🔍 Читающие методы (`host_call_json`)

Читающие вызовы выполняются синхронно («MAY BLOCK») в отдельном пуле воркеров ядра:

| Метод | Минимальный хост | Параметры запроса | Возвращаемые данные |
| :--- | :---: | :--- | :--- |
| `capabilities` | 74+ | `{}` | Поддерживаемые методы `read`, `actions`, `host_version` |
| `telegram.peer.v1` | 74+ | `{"peer":{"type":"user","id":123}}` | Информация о пользователе (`id`, `first_name`, `username`, `is_bot`, `is_contact`) |
| `telegram.history.v1` | 74+ | `peer`, `limit` (1..200), `offset_id`, `add_offset`, `oldest`, `include_text` | Массив сообщений `messages` |
| `telegram.dialogs.v1` | 74+ | `limit` (1..200), `folder_id` (0/1), `exclude_pinned`, `offset` | Массив `dialogs`, курсор пагинации `next`, флаг `complete` |
| `telegram.reply_file.v1` | 74+ | `{}` | Путь к скачанному вложению reply: `path`, `file_name`, `mime_type`, `size` |
| `telegram.poll.scan.v1` | 87+ | `peer` / `chat_id`, `id` (msg_id) | Опрос: `question`, `options`, `closed`, `public_voters`, `non_voters` |
| `telegram.delme.v1` | 87+ | `peer` / `chat_id` | Количество собственных сообщений пользователя в чате: `count` |
| `telegram.invite.export.v1` | 87+ | `peer` / `chat_id`, `title`, `expire_date`, `usage_limit` | Экспортированная invite-ссылка: `link` |
| **`telegram.channel.join.v1`** | **110+** | `link` (URL/invite), `username` (@channel), или `channel_id` / `chat_id`, `mute` (bool), `archive` (bool) | Вступление в публичный или приватный канал/супергруппу |
| **`telegram.channel.leave.v1`** | **110+** | `channel_id` / `chat_id` / `id` | Выход из канала/супергруппы |
| **`telegram.giveaway.info.v1`** | **110+** | `peer` / `chat_id`, `msg_id` | Информация о розыгрыше Telegram Premium / Stars (`participating`, `status`, `winner`, `stars_prize`) |
| **`telegram.message.giveaway.v1`**| **110+** | `peer` / `chat_id`, `id` (msg_id) | Инспекция розыгрыша из медиа сообщения (`countries_iso2`, `months`, `stars`, `channels`) |
| **`telegram.stargift.info.v1`** | **111+** | `slug` (например `"SnakeBox-190727"`) | Информация об уникальном подарке Telegram (NFT): владелец, адрес TON, атрибуты |
| **`telegram.contacts.search.v1`** | **111+** | `q` (поисковая строка), `limit` (1..50) | Поиск пользователей и контактов в Telegram по имени / юзернейму |
| **`telegram.stargifts.saved.v1`** | **112+** | `self` / `user_id` / `username`, `offset`, `limit` (1..100) | Список сохранённых подарков профиля (обычные, лимитированные, NFT, скрытые) |
| **`telegram.stargift.value.v1`** | **112+** | `slug` | Оценочная стоимость уникального NFT-подарка (`currency`, `value`, `floor_price`, `average_price`) |
| **`telegram.stars.summary.v1`** | **112+** | `limit` (1..100), `max_pages` (1..200) | Текущий баланс Telegram Stars и сводка транзакций (`total_tx`, `sent`, `received`) |
| **`telegram.chat.default_rights.v1`** | **112+** | `chat_id`, `closed` (bool) или флаги `send_*`, `until_date` | Закрытие/открытие чата и настройка прав участников по умолчанию |
| **`telegram.chat.slowmode.v1`** | **112+** | `chat_id`, `seconds` (`0..3600`) | Включение/отключение медленного режима (Slow Mode) в супергруппе |
| **`telegram.join_requests.list.v1`** | **112+** | `chat_id`, `limit` (1..100) | Список заявок на вступление в чат/канал (`count`, `requests[]`) |
| **`telegram.join_requests.resolve_all.v1`** | **112+** | `chat_id`, `approved` (bool), `link` (опц.) | Массовое одобрение или отклонение всех заявок на вступление |
| **`telegram.chat.participants.v1`** | **112+** | `chat_id`, `offset`, `limit` (1..200) | Список участников супергруппы с датой вступления (`date`), ролью и флагами (`is_bot`, `deleted`) |
| **`telegram.peer.avatar.v1`** | **119+** | `out_path` (путь сохранения JPEG), опционально `username` (`@user`/канал), `user_id` или `chat_id` (иначе текущий чат) | Скачивание аватарки пользователя/чата/канала через MTProto: `path`, `size` (или `error`: `no_avatar`, `avatar_download_failed`) |

### 🆕 Новые читающие сервисы Host 121 (Kotogram v0.4.24+)

#### Сообщения, медиа, опросы и черновики
| Метод | C++ обёртка (`koto::services`) | Параметры запроса | Назначение / возвращаемые данные |
| :--- | :--- | :--- | :--- |
| `telegram.messages.search.v1` | `messages_search` | `chat_id`, `q`, `filter`, `from_id`, `limit`, `offset_id` | Поиск сообщений в чате по тексту/фильтру/автору |
| `telegram.messages.search_global.v1` | `messages_search_global` | `q`, `limit`, `offset_rate`, `offset_id` | Глобальный поиск сообщений по всем чатам |
| `telegram.messages.get.v1` | `messages_get` | `chat_id`, `ids` (`[id1, ...]`) | Получение конкретных сообщений по ID |
| `telegram.messages.send.v1` | `messages_send` | `chat_id`, `text`, `parse_mode`, `reply_to_msg_id`, `top_msg_id`, `schedule_date`, `silent`, `noforwards`, `no_webpage`, `effect_id` | Расширенная отправка сообщения (в т.ч. в топик, отложенное, с эффектом) |
| `telegram.messages.edit.v1` | `messages_edit` | `chat_id`, `msg_id`, `text`, `parse_mode`, `no_webpage` | Редактирование сообщения по `chat_id` и `msg_id` |
| `telegram.messages.delete.v1` | `messages_delete` | `chat_id`, `ids` (`[...]`), `revoke` (bool) | Удаление списка сообщений |
| `telegram.messages.forward.v1` | `messages_forward` | `from_chat_id`, `to_chat_id`, `ids`, `drop_author`, `drop_captions`, `silent`, `top_msg_id` | Пересылка сообщений (в т.ч. без автора / подписей / в топик) |
| `telegram.messages.pin.v1` | `messages_pin` | `chat_id`, `msg_id`, `unpin`, `silent`, `pm_oneside` | Закрепление или открепление сообщения |
| `telegram.messages.unpin_all.v1` | `messages_unpin_all` | `chat_id`, `topic_id` (опц.) | Открепление всех сообщений в чате / топике |
| `telegram.messages.typing.v1` | `messages_typing` | `chat_id`, `action` (`typing`, `upload_photo`, `record_audio`, `cancel`, …), `top_msg_id` | Отправка статуса набора / действия в чат |
| `telegram.messages.scheduled.v1` | `messages_scheduled` | `chat_id`, `action` (`list`/`send`/`delete`), `ids` | Просмотр, немедленная отправка или удаление отложенных сообщений |
| `telegram.messages.translate.v1` | `messages_translate` | `text` (или `chat_id`+`ids`), `to_lang` (`"ru"`, `"en"`, …) | Встроенный перевод текста средствами Telegram MTProto |
| `telegram.messages.transcribe.v1` | `messages_transcribe` | `chat_id`, `msg_id` | Расшифровка голосового / видеосообщения в текст |
| `telegram.messages.views.v1` | `messages_views` | `chat_id`, `ids`, `increment` (bool) | Просмотры, пересылки и счётчики ответов по сообщениям |
| `telegram.messages.read_receipts.v1` | `messages_read_receipts` | `chat_id`, `msg_id` | Список пользователей, прочитавших сообщение в группе |
| `telegram.messages.replies.v1` | `messages_replies` | `chat_id`, `msg_id`, `limit` | Комментарии / тред ответов к сообщению |
| `telegram.reactions.list.v1` | `reactions_list` | `chat_id`, `msg_id`, `limit` | Список пользователей и их реакций на сообщении |
| `telegram.poll.vote.v1` | `poll_vote` | `chat_id`, `msg_id`, `options` (`[0, ...]`) | Голосование в опросе или викторине |
| `telegram.drafts.set.v1` | `draft_set` | `chat_id`, `text`, `reply_to_msg_id`, `parse_mode` | Установка или очистка черновика в чате |
| `telegram.saved.tags.v1` | `saved_tags` | `{}` | Список тегов реакций в «Избранном» (Saved Messages) |
| `telegram.media.download.v1` | `media_download` | `chat_id`, `msg_id`, `out_path` | Скачивание медиа любого сообщения в файл |
| `telegram.media.send.v1` | `media_send` | `chat_id`, `type` (`file`/`photo`/`video`/`audio`/`voice`/`gif`/`dice`/`location`/`contact`), `path`, `caption`, `parse_mode`, `spoiler`, `reply_to_msg_id`, `top_msg_id` | Универсальная отправка медиа, кубика (`dice`), геопозиции или контакта |
| `telegram.media.save_ref.v1` | `media_save_ref` | `chat_id`, `msg_id`, `caption` | Сохранение ссылки-референса на медиа в Избранное |
| `telegram.media.send_ref.v1` | `media_send_ref` | `to_chat_id`, `saved_msg_id`, `from_chat_id`, `caption`, `reply_to_msg_id`, `top_msg_id` | Повторная отправка медиа по сохранённому референсу без перезагрузки |

#### Чаты, форумы, администрирование и папки
| Метод | C++ обёртка (`koto::services`) | Параметры запроса | Назначение / возвращаемые данные |
| :--- | :--- | :--- | :--- |
| `telegram.chat.admins.v1` | `chat_admins` | `chat_id`, `limit` | Список администраторов чата и их прав/титулов |
| `telegram.chat.admin_log.v1` | `chat_admin_log` | `chat_id`, `q`, `limit` | Журнал недавних действий администраторов (Admin Log) |
| `telegram.chat.admin_promote.v1` | `chat_admin_promote` | `chat_id`, `user_id`, права `change_info`, `post_messages`, `ban_users`, …, `rank` | Назначение/снятие администратора и выдача прав |
| `telegram.chat.ban.v1` | `chat_ban` | `chat_id`, `user_id`, `until_date`, флаги ограничений (`view_messages`, `send_messages`, …) | Бан / мут / снятие ограничений в супергруппе |
| `telegram.chat.edit.v1` | `chat_edit` | `chat_id`, `title`, `about`, `noforwards` | Изменение названия, описания и защиты от пересылки чата |
| `telegram.chat.edit_rank.v1` | `chat_edit_rank` | `chat_id`, `user_id`, `rank` | Изменение кастомного титула (ранга) администратора |
| `telegram.chat.boosts.v1` | `chat_boosts` | `chat_id` | Список бустов и уровень буста канала/чата |
| `telegram.chat.invites.v1` | `chat_invites` | `chat_id`, `action` (`list`/`revoke`/`delete`), `link` | Управление пригласительными ссылками чата |
| `telegram.chat.invite_check.v1` | `chat_invite_check` | `link` / `hash` | Проверка invite-ссылки без вступления (`chatInvite`) |
| `telegram.chat.common.v1` | `chat_common` | `user_id`, `limit` | Общие чаты с пользователем |
| `telegram.chat.add_user.v1` | `chat_add_user` | `chat_id`, `user_id`, `fwd_limit` | Приглашение пользователя в группу/канал |
| `telegram.chat.similar.v1` | `chat_similar` | `chat_id` (опц.) | Похожие каналы (`channels.getChannelRecommendations`) |
| `telegram.chat.set_auto_delete.v1` | `chat_set_auto_delete` | `chat_id`, `period` (сек, `0` = выкл) | Настройка таймера автоудаления сообщений (TTL) |
| `telegram.chat.toggle_noforwards.v1` | `chat_toggle_noforwards` | `chat_id`, `enabled` (bool) | Включение/отключение защиты контента от пересылки |
| `telegram.forum.topics.v1` | `forum_topics` | `chat_id`, `q`, `limit` | Список топиков (тем) форума |
| `telegram.forum.create_topic.v1` | `forum_create_topic` | `chat_id`, `title`, `icon_emoji_id` | Создание нового топика в форуме |
| `telegram.folders.list.v1` | `folders_list` | `{}` | Список пользовательских папок (Dialog Filters) |
| `telegram.dialog.manage.v1` | `dialog_manage` | `chat_id`, `archive`, `mute_until`, `pin`, `mark_unread` | Архивация, глушение, закрепление и пометка непрочитанным |

#### Пользователи, контакты, стикеры, сторис, инлайн и профиль
| Метод | C++ обёртка (`koto::services`) | Параметры запроса | Назначение / возвращаемые данные |
| :--- | :--- | :--- | :--- |
| `telegram.peer.resolve.v1` | `peer_resolve` | `target` (`@username`, `t.me/...`, числовой ID) | Резолв юзернейма/ссылки/ID в нормализованный `id`, `type`, `peer` |
| `telegram.user.photos.v1` | `user_photos` | `user_id`, `limit` | Список фото профиля пользователя |
| `telegram.contacts.list.v1` | `contacts_list` | `{}` | Полный список контактов аккаунта |
| `telegram.blocked.list.v1` | `blocked_list` | `offset`, `limit` | Список заблокированных пользователей |
| `telegram.stickers.set.v1` | `stickers_set` | `short_name` | Получение стикерпака по короткому имени |
| `telegram.stickers.search.v1` | `stickers_search` | `q` | Поиск стикерпаков |
| `telegram.stickers.my.v1` | `stickers_my` | `{}` | Список установленных стикерпаков пользователя |
| `telegram.stories.list.v1` | `stories_list` | `chat_id` / `user_id` | Активные сторис пользователя или канала |
| `telegram.inline.query.v1` | `inline_query` | `bot`, `query`, `chat_id`, `offset` | Выполнение inline-запроса к боту (`messages.getInlineBotResults`) |
| `telegram.account.birthday.v1` | `account_birthday` | `day`, `month`, `year` (опц.) | Обновление даты рождения в профиле |
| `telegram.account.personal_channel.v1` | `account_personal_channel` | `chat_id` (или `clear: true`) | Привязка или отвязка личного канала в профиле |

#### Системные сервисы Kotogram, HTTP и Raw TL
| Метод | C++ обёртка (`koto::services`) | Параметры запроса | Назначение / возвращаемые данные |
| :--- | :--- | :--- | :--- |
| `telegram.tl.invoke.v1` | `tl_invoke` | `method` (имя TL-метода), `params` (JSON) | Прямой вызов произвольного TL-метода MTProto с JSON-сериализацией |
| `http.request.v1` | `http_request` | `method` (`GET`/`POST`/`PUT`/`DELETE`…), `url`, `headers`, `body`, `timeout_ms` | Полноценный HTTP-клиент со статус-кодом, заголовками и телом ответа |
| `koto.msg_meta.v1` | `msg_meta` | `{}` | Полные метаданные текущего сообщения (`topic_id`, `fwd_from`, `media`, `reactions`, `views`, `is_service`, …) |
| `koto.reply_meta.v1` | `reply_meta` | `{}` | Полные метаданные сообщения, на которое дан reply |
| `koto.chat_full.v1` | `chat_full` | `chat_id` (опц.), `account_id` (опц., ID твинка) | Полная информация о чате с поддержкой запроса от имени выбранного твинка (таймаут 15с) |
| `koto.timer.set.v1` | `timer_set` | `id`, `interval_ms`, `repeat` (bool) | Создание одноразового или периодического таймера модуля (вызывает `on_timer`) |
| `koto.timer.cancel.v1` | `timer_cancel` | `id` | Отмена таймера модуля по `id` |
| `koto.overlay_bar.v1` | `overlay_bar` | `action` (`show`/`hide`/`toggle`/`state`), опц. `title`, `buttons` | Управление плавающей панелью быстрого доступа поверх экрана (Combat/Overlay Bar) |

#### Rich Messages, HTML-виджеты и расширенные топики форумов (Layer 237 / Host 122+)
| Метод | C++ обёртка (`koto::services`) | Параметры запроса | Назначение / возвращаемые данные |
| :--- | :--- | :--- | :--- |
| `telegram.messages.send.v1` *(обновлён)* | `rich_send_html` / `rich_send_md` | `chat_id`, `rich_message` (`{html, markdown, blocks, rtl, noautolink, files}`), опц. `reply_to_msg_id`, `topic_id` | Отправка Rich Message напрямую от Premium-аккаунта (`messages.sendMessage#fef48f62`) |
| `telegram.messages.edit.v1` *(обновлён)* | `rich_edit_html` | `chat_id`, `msg_id`, `rich_message` | Редактирование Rich Message (`messages.editMessage#b106e66c`) |
| `telegram.inline.rich.v1` | `rich_inline_send` | `chat_id`, `html`/`markdown`/`blocks`, опц. `title`, `description`, `buttons`, `reply_to_msg_id`, `topic_id` | Отправка Rich Message с таблицами и кнопками внутри текста через инлайн-бота (`inputBotInlineMessageRichMessage#b43df56c`), возвращает `msg_id` и `rich_token` |
| `telegram.inline.rich_edit.v1` | `rich_inline_edit` | `rich_token` (или `inline_msg_id`), `html`/`markdown`/`blocks`, опц. `buttons` | Редактирование инлайн Rich Message на месте (`messages.editInlineBotMessage#a423bb51`) |
| `telegram.rich.get.v1` | `rich_get` | `chat_id`, `msg_id` | Получение полной структуры `RichMessage` (`messages.getRichMessage#501569cf`) |
| `telegram.rich.translate.v1` | `rich_translate` | `to_lang`, `chat_id`+`ids`/`msg_id` или `rich_message`, опц. `tone` | Перевод Rich Message (`messages.translateRichMessage#1a542004`) |
| `telegram.rich.compose_ai.v1` | `rich_compose_ai` | `rich_message`, `proofread`, `emojify`, `translate_to_lang` | AI-редактура Rich Message (`messages.composeRichMessageWithAI#8d7ae6af`) |
| `telegram.bot.widget.send.v1` | `bot_widget_send` | `chat_id`, `html` (или `widget_id`), `width`, `height`, `allow_queries`, `shared_widget`, `public_data`, `chat_data` | Отправка HTML-виджета от бота (`inputMediaWidget#44f6c04e`) |
| `telegram.bot.widget.edit.v1` | `bot_widget_edit` | `chat_id`+`msg_id` или `rich_token`, `public_data`, `chat_data` | Обновление данных HTML-виджета (`messages.editMessageWidgetData`) |
| `telegram.bot.settings.v1` | `bot_settings` | `forum_view`, `forum_can_manage_topics`, `forum_sidebar`, `inline_mode`, `callback_mode`, … | Настройка бота через `bots.setBotSettings#7cc0c0ca` |
| `telegram.forum.topics.v1` *(обновлён)* | `forum_topics` | `chat_id`, `q`, `icon_emoji_id`, `closed`, `limit`, `offset_*` | Список топиков с фильтрами Layer 237 (`icon_emoji_id`, `closed`) и `top_icons` |
| `telegram.forum.topics_by_id.v1` | `forum_topics_by_id` | `chat_id`, `topics` (`[int, ...]`) или `topic_id` | Получение топиков по ID (`messages.getForumTopicsByID#af0a4a08`) |
| `telegram.forum.edit_topic.v1` | `forum_edit_topic` | `chat_id`, `topic_id`, опц. `title`, `icon_emoji_id`, `closed`, `hidden` | Редактирование/закрытие/скрытие топика (`messages.editForumTopic#cecc1134`) |
| `telegram.forum.delete_topic.v1` | `forum_delete_topic` | `chat_id`, `topic_id` | Полное удаление топика и его истории (`messages.deleteTopicHistory#d2816f10`) |
| `telegram.forum.pin_topic.v1` | `forum_pin_topic` | `chat_id`, `topic_id`, `pinned` (bool) | Закрепление/открепление топика (`messages.updatePinnedForumTopic#175df251`) |
| `telegram.forum.reorder_pinned.v1` | `forum_reorder_pinned` | `chat_id`, `order` (`[int, ...]`), `force` (bool) | Сортировка закреплённых топиков (`messages.reorderPinnedForumTopics#e7841f0`) |
| `telegram.forum.toggle.v1` | `forum_toggle` | `chat_id`, `enabled`, `tabs`, `sidebar` | Включение/выключение форума с выбором `tabs` и `sidebar` (`channels.toggleForum#a2952b54`) |
| `telegram.history.v1` *(обновлён)* | `history` | `peer`, `limit`, опц. `topic_id` / `top_msg_id` | При указании `topic_id` читает ленту именно этого топика (`messages.getReplies`) |

#### Каналы, реакции и статистика (Layer 237 / Host 122+, поддержка `account_id` твинка)
| Метод | C++ обёртка (`koto::services`) | Параметры запроса | Назначение / возвращаемые данные |
| :--- | :--- | :--- | :--- |
| `telegram.messages.react.v1` | `messages_react` | `chat_id`, `msg_id`, `emoji` / `document_id` / `reactions` / `clear`, опц. `big`, `account_id` | Установка или снятие реакции (обычной или кастом-эмодзи), в т. ч. с твинка |
| `telegram.messages.paid_react.v1` | `messages_paid_react` | `chat_id`, `msg_id`, `count`, опц. `anonymous`, `account_id` | Отправка платной реакции за Telegram Stars (`messages.sendPaidReaction`) |
| `telegram.channel.discussion.v1` | `channel_discussion` | `chat_id`, `msg_id` | Получение привязанной группы и корневого `root_msg_id` комментариев поста |
| `telegram.channel.set_discussion.v1` | `channel_set_discussion` | `chat_id`, `group_chat_id` (или `list_available: true`) | Привязка/отвязка группы комментариев или список доступных групп |
| `telegram.channel.suggested_post.v1` | `channel_suggested_post` | `chat_id`, `msg_id`, `reject`, опц. `schedule_date`, `reject_comment` | Одобрение, планирование или отклонение предложенного поста (`suggested_post`) |
| `telegram.channel.paid_price.v1` | `channel_paid_price` | `chat_id`, `stars`, `broadcast_messages_allowed` | Настройка цены платных сообщений в ЛС канала (`monoforum`) |
| `telegram.channel.stats.v1` | `channel_stats` | `chat_id`, `type` (`broadcast`/`megagroup`/`message`/`forwards`/`story`/`poll`), опц. `msg_id`, `dark` | Статистика канала, группы, поста, публичных репостов, сторис и опросов (`stats.*`) |
| `telegram.channel.settings.v1` | `channel_settings` | `chat_id`, опц. `signatures`, `profiles`, `autotranslation`, `join_request`, `guard_bot`, `restrict_sponsored`, `anti_spam`, `color`, `emoji_status_id`, `boosts_to_unblock`, `main_profile_tab` | Универсальная настройка параметров и оформления канала Layer 237 |
| `telegram.channel.search_posts.v1` | `channel_search_posts` | `hashtag` / `query`, `limit`, опц. `allow_paid_stars` | Глобальный поиск по публичным постам каналов (`channels.searchPosts`) |
| `telegram.channel.export_link.v1` | `channel_export_link` | `chat_id`, `msg_id`, опц. `grouped`, `thread` | Экспорт прямой ссылки и HTML-вставки на пост канала |
| `telegram.channel.send_as.v1` | `channel_send_as` | `chat_id`, опц. `for_paid_reactions`, `for_live_stories` | Список доступных пиров «отправлять от имени» |
| `telegram.channel.boost.v1` | `channel_boost` | `chat_id`, опц. `slots` | Применение буста Telegram Premium к каналу |
| `telegram.channel.delete.v1` | `channel_delete` | `chat_id` | Удаление канала (`channels.deleteChannel`) |
| `telegram.channel.personal_history.v1` | `channel_personal_history` | `chat_id` (user_id), `limit` | История постов личного канала пользователя |

> **Поддержка твинков (Host 122+):** любой Host-сервис `telegram.*` принимает опциональный параметр `account_id` (UID твинка) для выполнения RPC от имени выбранного твинка.

> **Примечание по кэшированию пользователей (Host 121+):** функции `api->user_username` и `api->user_full_json` теперь автоматически используют механизм **stale-while-revalidate** для всех модулей (включая сторонние): закэшированные пользователи возвращаются за 0 мс, а устаревшие записи (>5 мин) обновляются в фоне без блокировки обработчика.

---

## ⚡ Действия-интенты (`host_action_json`)

Действия ставятся в очередь намерений текущего контекста и исполняются ядром MTProto сразу после возврата из обработчика:

| Метод | Минимальный хост | Параметры запроса | Описание действия |
| :--- | :---: | :--- | :--- |
| **`telegram.channel.join.v1`** | **110+** | `link`, `username`, `channel_id`, `mute`, `archive` | Асинхронное вступление в канал |
| **`telegram.channel.leave.v1`** | **110+** | `channel_id` / `chat_id` | Асинхронный выход из канала |
| `telegram.block.v1` | 74+ | `{"peer":{"type":"user","id":123}}` | Блокировка пользователя в Telegram |
| `telegram.unblock.v1` | 74+ | `{"peer":{"type":"user","id":123}}` | Разблокировка пользователя |
| `telegram.report_spam.v1` | 74+ | `{"peer":{"type":"user","id":123}}` | Жалоба на спам |
| `telegram.clear_history.v1` | 74+ | `peer` / `chat_id`, `revoke` (bool) | Очистка истории переписки |
| `telegram.contact.add.v1` | 87+ | `user_id`, `first_name`, `last_name`, `phone` | Добавление в список контактов Telegram |
| `telegram.contact.delete.v1`| 87+ | `user_id` | Удаление пользователя из контактов |
| `telegram.poll.send.v1` | 87+ | `peer` / `chat_id`, `question`, `answers`, `quiz`, `correct_id` | Создание и отправка опроса / викторины |
| `telegram.delme.v1` | 87+ | `peer` / `chat_id`, `limit` | Массовое удаление своих сообщений |
| `telegram.invite.edit.v1` / `chat.revoke_invite` | 87+ | `chat_id`, `link`, `revoked: true` | Отзыв invite-ссылки чата |
| `telegram.chat.default_rights.v1` | 112+ | `chat_id`, `closed` (bool) или флаги `send_*`, `until_date` | Асинхронное изменение прав участников чата по умолчанию |
| `telegram.chat.slowmode.v1` | 112+ | `chat_id`, `seconds` (`0..3600`) | Асинхронное включение/отключение Slow Mode |
| `telegram.join_requests.resolve_all.v1` | 112+ | `chat_id`, `approved` (bool), `link` (опц.) | Асинхронное массовое одобрение/отклонение заявок на вступление |

---

## 💡 Примеры использования

### 1. Автоматическое вступление в канал и архивация (Host 110)
```cpp
#include "module_abi.h"
#include "koto_services.hpp"

static void cmd_join(koto_ctx* ctx, const koto_api* api) {
    const char* args = api->cmd_args(ctx);
    if (!args || !*args) {
        api->c_text(ctx, "Использование: .join <@channel | invite_url>");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    std::string resp = koto::services::channel_join(ctx, api, args, /*mute=*/true, /*archive=*/true);
    // resp: {"schema":1,"ok":true}
    api->c_text(ctx, "✅ Успешно вступили в канал (заглушен и перемещён в архив)");
    api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
}
```

### 2. Проверка результатов розыгрыша (Host 110)
```cpp
#include "module_abi.h"
#include "koto_services.hpp"
#include "nlohmann/json.hpp"

static void cmd_check_gw(koto_ctx* ctx, const koto_api* api) {
    long long cid = api->chat_id(ctx);
    long long rid = api->reply_msg_id(ctx);
    if (!rid) {
        api->c_text(ctx, "Ответьте на сообщение с розыгрышем!");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }

    std::string res = koto::services::giveaway_info(ctx, api, cid, (int)rid);
    auto j = nlohmann::json::parse(res, nullptr, false);
    if (j.is_object() && j.value("ok", false)) {
        std::string status = j.value("status", "unknown");
        bool winner = j.value("winner", false);
        api->c_text(ctx, winner ? "🎉 Вы выиграли в этом розыгрыше!" : "Увы, выигрыш не выпал.");
    } else {
        api->c_text(ctx, "Не удалось получить информацию о розыгрыше.");
    }
    api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
}
```

### 3. Получение информации об уникальном подарке (Host 111)
```cpp
#include "module_abi.h"
#include "koto_services.hpp"
#include "nlohmann/json.hpp"

static void cmd_nft(koto_ctx* ctx, const koto_api* api) {
    std::string slug = "SnakeBox-190727";
    std::string res = koto::services::stargift_info(ctx, api, slug);
    auto j = nlohmann::json::parse(res, nullptr, false);
    if (j.is_object() && j.value("ok", false)) {
        std::string title = j.value("title", "");
        int num = j.value("num", 0);
        std::string owner = j.value("owner_name", "Скрыт");
        api->c_text(ctx, ("🎁 Подарок: " + title + " #" + std::to_string(num) + "\nВладелец: " + owner).c_str());
    } else {
        api->c_text(ctx, "Подарок не найден или скрыт.");
    }
    api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
}
```

### 4. Скачивание аватарки пользователя или чата (Host 119)
```cpp
#include "module_abi.h"
#include "koto_services.hpp"
#include "nlohmann/json.hpp"

static void cmd_ava(koto_ctx* ctx, const koto_api* api) {
    if (!koto::services::available(ctx, api, 119)) {
        api->c_text(ctx, "Требуется KoteLoader Host 119+.");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
        return;
    }
    std::string out = std::string(api->cache_dir(ctx)) + "/peer_avatar.jpg";
    std::string res = koto::services::peer_avatar_username(ctx, api, out, "@durov");
    auto j = nlohmann::json::parse(res, nullptr, false);
    if (j.is_object() && j.value("ok", false)) {
        api->c_send_file(ctx, api->chat_id(ctx), out.c_str(), KOTO_SEND_AS_PHOTO);
    } else {
        api->c_text(ctx, "Аватарка недоступна.");
        api->c_edit(ctx, KOTO_NO_LINK_PREVIEW);
    }
}
```

Из Lua (Host 119+):
```lua
local path = koto.cache_dir() .. "/avatar.jpg"
local res = koto.host_call_json("telegram.peer.avatar.v1",
    '{"out_path":"' .. path .. '","username":"durov"}')
```
