CREATE DATABASE IF NOT EXISTS retail CHARACTER SET utf8mb4;
USE retail;

DROP TABLE IF EXISTS order_events;
DROP TABLE IF EXISTS payments;
DROP TABLE IF EXISTS order_items;
DROP TABLE IF EXISTS orders;
DROP TABLE IF EXISTS products;
DROP TABLE IF EXISTS users;

CREATE TABLE users (
  id         INT AUTO_INCREMENT PRIMARY KEY,
  username   VARCHAR(32)  NOT NULL UNIQUE,
  pw_hash    VARCHAR(160) NOT NULL,
  role       ENUM('admin','staff','customer') NOT NULL DEFAULT 'customer',
  full_name  VARCHAR(80)  NOT NULL DEFAULT '',
  email      VARCHAR(120) NOT NULL DEFAULT '',
  created_at TIMESTAMP    NOT NULL DEFAULT CURRENT_TIMESTAMP
) ENGINE=InnoDB;

-- stock is the physical count; received is every unit ever added, so that
-- stock + units_sold = received must always hold (checked by the auditor).
CREATE TABLE products (
  id            INT AUTO_INCREMENT PRIMARY KEY,
  sku           VARCHAR(24)  NOT NULL UNIQUE,
  name          VARCHAR(80)  NOT NULL,
  description   TEXT,
  category      VARCHAR(32)  NOT NULL DEFAULT 'general',
  price_cents   INT          NOT NULL,
  stock         INT          NOT NULL DEFAULT 0,
  received      INT          NOT NULL DEFAULT 0,
  low_threshold INT          NOT NULL DEFAULT 5,
  active        TINYINT      NOT NULL DEFAULT 1
) ENGINE=InnoDB;

CREATE TABLE orders (
  id            BIGINT AUTO_INCREMENT PRIMARY KEY,
  user_id       INT          NOT NULL,
  idem_key      VARCHAR(64)  NOT NULL UNIQUE,
  status        ENUM('PLACED','PAID','PACKED','SHIPPED','DELIVERED','CANCELLED') NOT NULL,
  total_cents   BIGINT       NOT NULL,
  pay_txn       VARCHAR(40)  NULL,
  cancel_reason VARCHAR(80)  NULL,
  created_at    TIMESTAMP    NOT NULL DEFAULT CURRENT_TIMESTAMP,
  updated_at    TIMESTAMP    NOT NULL DEFAULT CURRENT_TIMESTAMP ON UPDATE CURRENT_TIMESTAMP,
  INDEX (user_id), INDEX (status, updated_at),
  FOREIGN KEY (user_id) REFERENCES users(id)
) ENGINE=InnoDB;

CREATE TABLE order_items (
  order_id   BIGINT NOT NULL,
  product_id INT    NOT NULL,
  qty        INT    NOT NULL,
  unit_cents INT    NOT NULL,
  PRIMARY KEY (order_id, product_id),
  FOREIGN KEY (order_id)   REFERENCES orders(id),
  FOREIGN KEY (product_id) REFERENCES products(id)
) ENGINE=InnoDB;

CREATE TABLE payments (
  id         BIGINT AUTO_INCREMENT PRIMARY KEY,
  order_id   BIGINT      NOT NULL UNIQUE,
  idem_key   VARCHAR(64) NOT NULL,
  txn        VARCHAR(40) NOT NULL,
  cents      BIGINT      NOT NULL,
  created_at TIMESTAMP   NOT NULL DEFAULT CURRENT_TIMESTAMP,
  FOREIGN KEY (order_id) REFERENCES orders(id)
) ENGINE=InnoDB;

CREATE TABLE order_events (
  id       BIGINT AUTO_INCREMENT PRIMARY KEY,
  order_id BIGINT      NOT NULL,
  status   VARCHAR(16) NOT NULL,
  note     VARCHAR(120) NOT NULL DEFAULT '',
  ts       TIMESTAMP   NOT NULL DEFAULT CURRENT_TIMESTAMP,
  INDEX (order_id)
) ENGINE=InnoDB;
