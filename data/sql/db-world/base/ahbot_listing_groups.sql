CREATE TABLE IF NOT EXISTS `mod_auctionhousebot_listing_group` (
  `id` tinyint unsigned NOT NULL,
  `name` varchar(64) NOT NULL DEFAULT '',
  `max_auctions` int unsigned NOT NULL DEFAULT 0 COMMENT 'Simultaneous auctions per auction house',
  `price_multiplier_min` float NOT NULL DEFAULT 1,
  `price_multiplier_max` float NOT NULL DEFAULT 1,
  PRIMARY KEY (`id`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS `mod_auctionhousebot_listing_item` (
  `item` int unsigned NOT NULL,
  `group_id` tinyint unsigned NOT NULL,
  `cost_id` int unsigned NOT NULL COMMENT 'mod_auctionhousebot_listing_cost.cost_id',
  PRIMARY KEY (`item`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;

CREATE TABLE IF NOT EXISTS `mod_auctionhousebot_listing_cost` (
  `cost_id` int unsigned NOT NULL,
  `material` int unsigned NOT NULL,
  `count` float NOT NULL DEFAULT 1,
  PRIMARY KEY (`cost_id`, `material`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_unicode_ci;
