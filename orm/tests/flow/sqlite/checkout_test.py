"""Check the receipt and persisted rows, including rollback on a duplicate order."""

from contextlib import closing
import sqlite3
import subprocess
import sys

from run_schema_test import schema_environment


def check_order(database, expected_stock):
    with closing(sqlite3.connect(database)) as db:
        stock = db.execute("SELECT id, in_stock FROM products ORDER BY id").fetchall()
        lines = db.execute("SELECT order_id, product_id, quantity, unit_cents "
                           "FROM order_lines ORDER BY product_id").fetchall()
    if stock != expected_stock or lines != [(1001, 11, 2, 1250), (1001, 22, 3, 450)]:
        raise AssertionError((stock, lines))


program, plugin, dbtools, ddl = sys.argv[1:]
with schema_environment(plugin, dbtools, ddl) as environment:
    database = environment["ORM_SCHEMA_DB"]
    receipt = subprocess.run([program], env=environment, stdout=subprocess.PIPE,
                             text=True, check=True).stdout
    print(receipt, end="")
    if receipt.splitlines() != ["Product 11 x 2 = 2500 cents, remaining 8",
                                "Product 22 x 3 = 1350 cents, remaining 5",
                                "Order 1001 total 3850 cents"]:
        raise AssertionError("Unexpected checkout receipt")
    check_order(database, [(11, 8), (22, 5)])

    duplicate = subprocess.run([program], env=environment, capture_output=True, text=True)
    if (duplicate.returncode != 1 or duplicate.stdout or
            "UNIQUE constraint failed: order_lines.order_id, order_lines.product_id" not in duplicate.stderr):
        raise AssertionError(duplicate)
    check_order(database, [(11, 8), (22, 5)])

    with closing(sqlite3.connect(database)) as db:
        db.execute("UPDATE products SET in_stock = 1 WHERE id = 22")
        db.commit()
    insufficient = subprocess.run([program], env=environment, capture_output=True, text=True)
    if (insufficient.returncode != 1 or insufficient.stdout or
            insufficient.stderr.strip() != "Insufficient stock"):
        raise AssertionError(insufficient)
    check_order(database, [(11, 8), (22, 1)])
