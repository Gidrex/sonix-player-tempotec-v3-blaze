#ifndef YANDEXSESSION_H
#define YANDEXSESSION_H
#include "yandex.h"
// Session is stored beside device_config.ini, outside its 128-byte value limit.
// Calls block and belong to the Yandex worker. Import accepts the card token
// only after verifying it with the API. Files are never logged.
bool yandexsession_load(yandex_t *c);
bool yandexsession_import(yandex_t *c, const char *card_root);
bool yandexsession_logout(void);
#endif
