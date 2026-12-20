#ifndef ORM_SCHEMA_HPP
#define ORM_SCHEMA_HPP

#include "orm.hpp"

#include <algorithm>
#include <initializer_list>

namespace orm {

enum class schema_issue {
  missing_table, missing_column, extra_column, column_type, nullability,
  primary_key, generated_column, missing_index, extra_index, index_definition,
  missing_foreign_key, extra_foreign_key
};

struct schema_difference {
  schema_issue issue;
  std::string object;

  [[nodiscard]] std::string_view object_name() const & noexcept { return object; }
  std::string_view object_name() const && = delete;
};

namespace detail {
// Specializations come from salts-idlc's normalized database template context.
template <typename Row> struct sqlite_schema;
template <typename Row, typename = void> inline constexpr bool has_sqlite_schema = false;
template <typename Row> inline constexpr bool has_sqlite_schema<Row,
    std::void_t<decltype(sqlite_schema<Row>::mapping), decltype(sqlite_schema<Row>::indexes()),
                decltype(sqlite_schema<Row>::foreign_keys())>> = true;

constexpr const char *sql_name(const char *name, std::string_view quoted) {
  // SQLite quotes identifiers with double quotes. Reject C++ escapes and
  // concatenated literals that would silently change the physical name.
  if (quoted.size() < 3 || quoted.front() != '"' || quoted.back() != '"' ||
      quoted.substr(1, quoted.size() - 2) != name ||
      quoted.find('.') != std::string_view::npos)
    throw "expected an unqualified ORM identifier";
  return name;
}

struct sqlite_column {
  const char *member;
  const char *name;
  std::string_view type;
  std::string_view constraints;
  bool unique;
  std::size_t primary_key = 0;

  // SaltsUtils 0.1.18 exposes nullability and identity as leading tokens in
  // sql_constraints. A DEFAULT or CHECK can itself contain these words.
  constexpr bool required() const {
    constexpr std::string_view prefix = "NOT NULL";
    return constraints.substr(0, prefix.size()) == prefix;
  }
  constexpr bool identity() const {
    constexpr std::string_view prefix = "NOT NULL PRIMARY KEY AUTOINCREMENT";
    return constraints.substr(0, prefix.size()) == prefix;
  }
  void validate(const cmeta_data_desc &data, bool nullable, bool defaulted) const {
    const auto kind = data.kind;
    const bool compatible =
        (type == "INTEGER" && (kind == CMETA_DATA_SINT || kind == CMETA_DATA_UINT ||
                               kind == CMETA_DATA_BOOL)) ||
        (type == "REAL" && kind == CMETA_DATA_FLOAT) ||
        (type == "TEXT" && kind == CMETA_DATA_STRING) ||
        (type == "BLOB" && kind == CMETA_DATA_BYTES);
    if (!compatible)
      throw status_error(ORM_STATUS_TYPE_ERROR, "CMeta field incompatible with SQLite storage");
    if (required() && nullable)
      throw status_error(ORM_STATUS_TYPE_ERROR, "nullable message field maps to NOT NULL");
    if (!required() && !nullable && !defaulted)
      throw status_error(ORM_STATUS_UNSUPPORTED, "optional column needs a message null binding or default");
  }
};

template <typename... Columns>
constexpr auto sqlite_mapping(const char *name, std::initializer_list<std::string_view> keys,
                              Columns... inputs) {
  compiled_table<sizeof...(inputs), sqlite_column> mapping{
      {name, {column(inputs.member, inputs.name)...}}, {inputs...}};
  std::size_t rank = 0;
  for (auto key_name : keys) {
    std::size_t i = 0;
    while (i < mapping.columns.size() && mapping.columns[i].member != key_name) ++i;
    if (i == mapping.columns.size() || mapping.declarations[i].primary_key)
      throw "invalid schema primary key";
    auto &field = mapping.declarations[i];
    field.primary_key = ++rank;
    mapping.columns[i].role = field.identity() ? column_role::generated_key : column_role::key;
  }
  return mapping;
}

struct sqlite_index {
  std::string name;
  bool unique;
  std::vector<std::string> columns;
  bool plain = true;
};

struct sqlite_foreign_key {
  std::string target;
  std::string on_delete;
  std::vector<std::pair<std::string, std::string>> columns;
  std::string on_update = "NO ACTION";
  // SQLite's pragma_foreign_key_list omits the declared constraint name.
  // Keep it for relationship selection, outside structural comparisons.
  std::string constraint{};

  bool operator==(const sqlite_foreign_key &other) const {
    return target == other.target && columns == other.columns &&
           on_delete == other.on_delete && on_update == other.on_update;
  }
};

// One read statement gives all PRAGMAs the same SQLite snapshot. Bind the
// requested table once. Restrict lookups to main even when temp shadows it.
inline constexpr char sqlite_catalog_query[] = R"SQL(
SELECT 0 AS kind, name, type, '', 0 AS ordinal, 0 AS part, 0, 0
FROM pragma_table_list WHERE schema='main' AND name=?1 AND type='table'
UNION ALL
SELECT 1, name, upper(type), '', cid, 0, "notnull", pk FROM pragma_table_xinfo(?1, 'main')
WHERE hidden=0
UNION ALL
SELECT 2, i.name, coalesce(x.name,''), i.origin, i.seq, x.seqno, i."unique",
       i.partial OR x."desc" OR x.coll!='BINARY' OR x.cid<0
FROM pragma_index_list(?1, 'main') AS i JOIN pragma_index_xinfo(i.name, 'main') AS x
WHERE i.origin!='pk' AND x."key"=1
UNION ALL
SELECT 3, "table", "from", coalesce("to",''), id, seq, on_delete, on_update
FROM pragma_foreign_key_list(?1, 'main')
UNION ALL
SELECT 4, name, '', '', cid, 0, 0, 0 FROM pragma_table_xinfo(?1, 'main') WHERE hidden!=0
ORDER BY kind, ordinal, part
)SQL";

class sqlite_catalog {
public:
  sqlite_catalog(connection &db, std::string_view table) {
    auto query = db.raw(sqlite_catalog_query).bind(table);
    orm_result_t *raw = nullptr;
    orm_error_init(&error_);
    check_status(orm_query_execute(query.native_handle(), &raw, &error_), error_);
    result_.reset(raw);
    check_status(orm_result_row_count(raw, &rows_, &error_), error_);
  }
  bool done() const { return row_ == rows_; }
  void advance() { ++row_; }
  std::int64_t integer(std::uint64_t column) {
    std::int64_t value;
    check_status(orm_result_get_int64(result_.get(), row_, column, &value, &error_), error_);
    return value;
  }
  std::string text(std::uint64_t column) {
    vstr value;
    check_status(orm_result_get_text(result_.get(), row_, column, &value, &error_), error_);
    return value.len ? std::string(value.data, value.len) : std::string{};
  }
private:
  std::unique_ptr<orm_result_t, decltype(&orm_result_destroy)> result_{nullptr, orm_result_destroy};
  orm_error_t error_{};
  std::uint64_t row_ = 0, rows_ = 0;
};

inline void compare_indexes(std::vector<schema_difference> &out,
                            const std::vector<sqlite_index> &expected,
                            std::vector<sqlite_index> &actual) {
  for (const auto &index : expected) {
    // Inline UNIQUE indexes have SQLite-assigned names. Match those by columns.
    const auto found = std::find_if(actual.begin(), actual.end(), [&](const auto &candidate) {
      return index.name == candidate.name &&
             (!index.name.empty() || index.columns == candidate.columns);
    });
    const auto &name = index.name.empty() ? index.columns.front() : index.name;
    if (found == actual.end()) {
      out.push_back({schema_issue::missing_index, name});
    } else {
      if (!found->plain || found->unique != index.unique || found->columns != index.columns)
        out.push_back({schema_issue::index_definition, name});
      actual.erase(found);
    }
  }
  for (const auto &extra : actual)
    out.push_back({schema_issue::extra_index, extra.name.empty() ? extra.columns.front() : extra.name});
}

template <typename Row>
std::vector<schema_difference> compare_schema(connection &db) {
  using schema = sqlite_schema<Row>;
  const auto &mapping = schema::mapping;
  const auto &plan = detail::mapping_for<Row>();
  detail::sqlite_catalog rows(db, plan.table_name());
  if (rows.done() || rows.integer(0) != 0)
    return {{schema_issue::missing_table, std::string(plan.table_name())}};
  rows.advance();
  std::vector<schema_difference> out;
  std::array<bool, detail::model_plan::capacity> seen{};
  std::vector<detail::sqlite_index> indexes;
  std::vector<detail::sqlite_foreign_key> foreign_keys;
  const auto &columns = mapping.declarations;
  for (; !rows.done(); rows.advance()) {
    const auto kind = rows.integer(0);
    const auto name = rows.text(1);
    if (kind == 1 || kind == 4) {
      const auto field = std::find_if(columns.begin(), columns.end(),
          [&](const auto &column) { return column.name == name; });
      if (field == columns.end()) {
        out.push_back({schema_issue::extra_column, name});
        continue;
      }
      seen[plan.find(field->member)] = true;
      if (kind == 4) {
        out.push_back({schema_issue::generated_column, name});
        continue;
      }
      if (field->type != rows.text(2)) out.push_back({schema_issue::column_type, name});
      if (field->required() != (rows.integer(6) != 0)) out.push_back({schema_issue::nullability, name});
      if (static_cast<std::int64_t>(field->primary_key) != rows.integer(7))
        out.push_back({schema_issue::primary_key, name});
    } else if (kind == 2) {
      if (rows.integer(5) == 0)
        indexes.push_back({rows.text(3) == "u" ? "" : name, rows.integer(6) != 0, {}});
      if (indexes.empty()) throw status_error(ORM_STATUS_INVALID_STATE, "invalid SQLite index sequence");
      indexes.back().columns.push_back(rows.text(2));
      if (rows.integer(7)) indexes.back().plain = false;
    } else if (kind == 3) {
      if (rows.integer(5) == 0)
        foreign_keys.push_back({name, rows.text(6), {}, rows.text(7)});
      if (foreign_keys.empty()) throw status_error(ORM_STATUS_INVALID_STATE, "invalid SQLite foreign key sequence");
      foreign_keys.back().columns.emplace_back(rows.text(2), rows.text(3));
    } else {
      throw status_error(ORM_STATUS_INVALID_STATE, "unknown SQLite catalog record");
    }
  }
  auto expected = schema::indexes();
  for (const auto &column : columns) {
    if (!seen[plan.find(column.member)]) out.push_back({schema_issue::missing_column, column.name});
    if (column.unique) expected.push_back({"", true, {column.name}});
  }
  detail::compare_indexes(out, expected, indexes);
  for (const auto &key : schema::foreign_keys()) {
    const auto found = std::find(foreign_keys.begin(), foreign_keys.end(), key);
    if (found == foreign_keys.end()) out.push_back({schema_issue::missing_foreign_key, key.target});
    else foreign_keys.erase(found);
  }
  for (const auto &extra : foreign_keys)
    out.push_back({schema_issue::extra_foreign_key, extra.target});
  return out;
}
} // namespace detail

// Synchronous and read-only. The returned list owns all diagnostic names.
template <typename Row>
[[nodiscard]] std::vector<schema_difference> sqlite_schema_diff(connection &db) {
  if constexpr (detail::has_sqlite_schema<Row>) {
    return detail::compare_schema<Row>(db);
  } else {
    static_assert(detail::has_sqlite_schema<Row>,
        "sqlite_schema_diff requires the table metadata from the generated SQLite .orm.hpp.");
  }
}
} // namespace orm
#endif
