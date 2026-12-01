#!/usr/bin/env bash
# Disposable loopback MySQL on the Ubuntu runner. No external server/installer.
set -euo pipefail
tls="$RUNNER_TEMP/turbodb-mysql-tls"
mkdir -p "$tls"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -sha256 \
  -days 2 -subj '/CN=TurboDB CI MySQL CA' \
  -addext 'basicConstraints=critical,CA:TRUE' -addext 'keyUsage=critical,keyCertSign,cRLSign' \
  -keyout "$tls/ca.key" -out "$tls/ca.pem"
openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -sha256 \
  -subj '/CN=localhost' -keyout "$tls/server.key" -out "$tls/server.csr"
cat > "$tls/server.ext" <<'EOF'
basicConstraints=critical,CA:FALSE
keyUsage=critical,digitalSignature
extendedKeyUsage=serverAuth
subjectAltName=DNS:localhost,IP:127.0.0.1
EOF
openssl x509 -req -in "$tls/server.csr" -CA "$tls/ca.pem" -CAkey "$tls/ca.key" \
  -CAcreateserial -days 2 -sha256 -extfile "$tls/server.ext" -out "$tls/server.pem"
sudo install -d -o mysql -g mysql -m 0750 /etc/mysql/turbodb-ci-tls
sudo install -o mysql -g mysql -m 0640 "$tls/ca.pem" "$tls/server.pem" /etc/mysql/turbodb-ci-tls/
sudo install -o mysql -g mysql -m 0600 "$tls/server.key" /etc/mysql/turbodb-ci-tls/server.key
sudo tee /etc/mysql/mysql.conf.d/99-turbodb-ci.cnf >/dev/null <<'EOF'
[mysqld]
bind-address=127.0.0.1
require_secure_transport=ON
ssl-ca=/etc/mysql/turbodb-ci-tls/ca.pem
ssl-cert=/etc/mysql/turbodb-ci-tls/server.pem
ssl-key=/etc/mysql/turbodb-ci-tls/server.key
tls-version=TLSv1.2
EOF
sudo systemctl restart mysql.service
MYSQL_PWD=root mysql --protocol=socket -uroot --batch <<'SQL'
CREATE DATABASE tdbci_a;
CREATE DATABASE tdbci_b;
CREATE USER 'tdbci'@'%' IDENTIFIED WITH caching_sha2_password BY 'tdbci_fixture' REQUIRE SSL;
GRANT SELECT, INSERT, UPDATE, DELETE, CREATE ON tdbci_a.* TO 'tdbci'@'%';
GRANT SELECT, INSERT, UPDATE, DELETE, CREATE ON tdbci_b.* TO 'tdbci'@'%';
SQL
for db in tdbci_a tdbci_b; do
  MYSQL_PWD=root mysql --protocol=socket -uroot --batch "$db" <<'SQL'
CREATE TABLE m3_probe(s BIGINT PRIMARY KEY) ENGINE=InnoDB;
INSERT INTO m3_probe VALUES(-42);
CREATE TABLE m4_driver(s BIGINT PRIMARY KEY,n BIGINT NOT NULL) ENGINE=InnoDB;
INSERT INTO m4_driver VALUES(-13,0);
CREATE TABLE structured_items(id BIGINT PRIMARY KEY,s BIGINT NOT NULL,note VARCHAR(64) NULL) ENGINE=InnoDB;
CREATE TABLE m5_values(id BIGINT PRIMARY KEY,n_null BIGINT NULL,u BIGINT UNSIGNED NOT NULL,b BLOB NOT NULL,
  decv DECIMAL(19,6) NOT NULL,d DATE NOT NULL,t TIME(6) NOT NULL,dt DATETIME(6) NOT NULL) ENGINE=InnoDB;
INSERT INTO m5_values VALUES(1,NULL,18446744073709551615,X'007FFF',
  1234567890123.456789,'2026-09-28','12:34:56.123456','2026-09-28 12:34:56.654321');
CREATE TABLE m5_constraint(id BIGINT PRIMARY KEY,note VARCHAR(64)) ENGINE=InnoDB;
INSERT INTO m5_constraint VALUES(1,'existing');
SQL
done
MYSQL_PWD=root mysql --protocol=socket -uroot --batch -e 'UPDATE tdbci_b.m4_driver SET n=100 WHERE s=-13'
export ORM_MYSQL_HOST=127.0.0.1 ORM_MYSQL_PORT=3306
export ORM_MYSQL_DATABASE=tdbci_a ORM_MYSQL_DATABASE_B=tdbci_b
export ORM_MYSQL_USER=tdbci ORM_MYSQL_PASSWORD=tdbci_fixture
export ORM_MYSQL_CA_FILE="$tls/ca.pem" ORM_MYSQL_SERVER_NAME=localhost
slate test --preset "$CI_PRESET" --build-dir "build/$CI_PRESET" --target orm_mysql_driver_live_test
