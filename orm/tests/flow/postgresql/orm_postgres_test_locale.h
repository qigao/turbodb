#ifndef ORM_POSTGRES_TEST_LOCALE_H
#define ORM_POSTGRES_TEST_LOCALE_H

#include <locale.h>
#include <string.h>

static int orm_postgres_test_use_comma_numeric_locale(char *saved_locale,
                                                       size_t capacity) {
  static const char *const candidates[] = {
      "German_Germany.1252", "de-DE", "de_DE.UTF-8", "fr_FR.UTF-8"};
  const char *current = setlocale(LC_NUMERIC, NULL);
  size_t index;
  if (current == NULL || strlen(current) >= capacity)
    return 0;
  (void)memcpy(saved_locale, current, strlen(current) + 1u);
  for (index = 0u; index < sizeof(candidates) / sizeof(candidates[0]); ++index) {
    if (setlocale(LC_NUMERIC, candidates[index]) != NULL &&
        localeconv()->decimal_point != NULL &&
        strcmp(localeconv()->decimal_point, ",") == 0)
      return 1;
  }
  (void)setlocale(LC_NUMERIC, saved_locale);
  return 0;
}

#endif
