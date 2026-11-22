USE retail;

-- demo accounts: admin/admin123  staff/staff123  alice/alice123  bob/bob123
INSERT INTO users (username, pw_hash, role, full_name, email) VALUES
 ('admin', '$6$seedsalta$3TAlDUDSognN3tYwHcaGRKCPLW7GZ/YeYUjDMTmI5SnuZ..lxPQ2oHtAKxDsD/IO3LK7SpcSTTMJF6GdfH9r41', 'admin',    'Store Admin',  'admin@store.local'),
 ('staff', '$6$seedsalts$5tya1CkwP9dLTPmWWilC2JSvhg0MAzKEXDgPTCTxd8EMxH5v9Xm3bwAlQUbLeoDCov9K3FKlCf3TM8pr1w0Ox1', 'staff',    'Warehouse Staff', 'staff@store.local'),
 ('alice', '$6$seedsalta$Kkqz//nGjoT3ah1x7Y06e9aLF8gG.nhdRQKP7sT1QinxGUcE6VWyBrDQT9AO0s1LUrBS0EWEya40jBk1TD.bQ1', 'customer', 'Alice Rao',    'alice@example.com'),
 ('bob',   '$6$seedsaltb$qclwIYU4aKq65qcgeLkd7EB/pRzoOG16Jih.YVXKxf5mxcIJ.xeyd01JeS9O5FOSzPceqwCDxdzK4JZBpBXR/1', 'customer', 'Bob Iyer',     'bob@example.com');

INSERT INTO products (sku, name, description, category, price_cents, stock, received, low_threshold) VALUES
 ('EL-001', 'Wireless Mouse',        'Ergonomic 2.4GHz wireless mouse',        'electronics',  79900, 120, 120, 10),
 ('EL-002', 'Mechanical Keyboard',   'Tenkeyless, brown switches',             'electronics', 349900,  60,  60, 8),
 ('EL-003', 'USB-C Hub 7-in-1',      'HDMI, 3x USB-A, SD, PD passthrough',     'electronics', 189900,  80,  80, 10),
 ('EL-004', '27" IPS Monitor',       '1440p, 75Hz, thin bezel',                'electronics', 1499900, 25,  25, 5),
 ('HM-001', 'Steel Water Bottle',    '750ml insulated bottle',                 'home',         59900, 200, 200, 20),
 ('HM-002', 'LED Desk Lamp',         'Dimmable, 3 colour temperatures',        'home',        129900,  70,  70, 10),
 ('HM-003', 'Cotton Bedsheet Set',   'Queen size, 300 thread count',           'home',        219900,  40,  40, 5),
 ('BK-001', 'Operating Systems Concepts', 'Silberschatz, Galvin, Gagne',       'books',       89900,  50,  50, 5),
 ('BK-002', 'The C Programming Language', 'Kernighan and Ritchie',             'books',       59900,  45,  45, 5),
 ('BK-003', 'Advanced Programming in the UNIX Environment', 'W. Richard Stevens', 'books',   129900,  30,  30, 5),
 ('ST-001', 'Notebook Pack (5)',     'Ruled A5 notebooks',                     'stationery',   39900, 300, 300, 30),
 ('ST-002', 'Gel Pen Set (10)',      'Smooth 0.5mm gel pens',                  'stationery',   29900, 250, 250, 25);
