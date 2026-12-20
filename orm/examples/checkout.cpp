#define DATABIND_NATIVE_ENABLE_CMETA
#include "checkout.data.h"
#undef DATABIND_NATIVE_ENABLE_CMETA
#define ORM_SQLITE_DECLARE_TABLE ORM_DECLARE_DATABIND_ROW
#define ORM_SQLITE_BIND_TABLE ORM_BIND_DATABIND_ROW
#include "checkout.orm.hpp"
#include <orm_session.hpp>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
void checkout(orm::connection &db, std::int32_t order_id) {
  orm::session cart(db);
  auto products = cart.load(db.select<Product>().where(orm::field(&Product::id).in({11, 22})));
  std::array<OrderLine, 2> lines{};
  if (products.size() != lines.size()) throw std::runtime_error("Missing product");

  for (std::size_t i = 0; i < products.size(); ++i) {
    auto *product = products[i];
    const auto quantity = product->id == 11 ? 2 : 3;
    if (product->stock < quantity) throw std::runtime_error("Insufficient stock");
    product->stock -= quantity;
    lines[i] = {order_id, product->id, quantity, product->price_cents};
  }
  cart.insert_many(lines);
  // The original stock guards each update. A conflict rolls back all four writes.
  cart.commit();
}

void print_receipt(orm::connection &db, std::int32_t order_id) {
  orm::session receipt(db);
  const auto lines = receipt.load(db.select<OrderLine>()
      .where(&OrderLine::order_id, order_id)
      .order_by(&OrderLine::unit_cents, orm::order::desc)
      .then_by(&OrderLine::product_id));
  if (lines.empty()) throw std::runtime_error("Order not found");
  const auto products = receipt.belongs_to<Product>(lines, orm::via(&OrderLine::product_id));
  std::int64_t total = 0;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const auto &line = *lines[i];
    const auto *product = products[i];
    if (!product) throw std::runtime_error("Missing order product");
    const auto amount = std::int64_t{line.unit_cents} * line.quantity;
    if (amount < 0 || amount > std::numeric_limits<std::int64_t>::max() - total)
      throw std::overflow_error("Invalid order amount");
    total += amount;
    std::cout << "Product " << product->id << " x " << line.quantity
              << " = " << amount << " cents, remaining " << product->stock << '\n';
  }
  std::cout << "Order " << order_id << " total " << total << " cents\n";
}
} // namespace

int main() {
  try {
    const auto plugin = std::getenv("ORM_SQLITE_PLUGIN");
    if (!plugin || !*plugin) throw std::runtime_error("Missing ORM_SQLITE_PLUGIN");
    orm::runtime runtime;
    constexpr std::string_view driver = "sqlite";
    runtime.load_driver(driver, plugin);
    const auto filename = std::getenv("ORM_SCHEMA_DB");
    if (!filename || !*filename) throw std::runtime_error("Missing ORM_SCHEMA_DB");
    auto db = runtime.connect(orm::config(driver).option("filename", filename));
    constexpr std::int32_t order_id = 1001;
    checkout(db, order_id);
    print_receipt(db, order_id);
    return EXIT_SUCCESS;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
