#pragma once

#define DATABIND_NATIVE_ENABLE_CMETA
#include "accounts.data.h"
#undef DATABIND_NATIVE_ENABLE_CMETA
#define ORM_SQLITE_DECLARE_TABLE ORM_DECLARE_DATABIND_ROW
#include "accounts.orm.hpp"
