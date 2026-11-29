DROP PROCEDURE IF EXISTS add_migration;
DELIMITER ??
CREATE PROCEDURE `add_migration`()
BEGIN
DECLARE v INT DEFAULT 1;
SET v = (SELECT COUNT(*) FROM `migrations` WHERE `id`='20261129000000');
IF v = 0 THEN
INSERT INTO `migrations` VALUES ('20261129000000');
-- Add your query below.
-- Baron Rivendare's Raise Dead 1-6: the Mindless Skeletons join his fight as they rise
-- (everyone on his threat list at zero threat), so the first heal pulls the wave to the
-- healer as on retail. Script: spell_rivendare_raise_dead (stratholme.cpp).
UPDATE `spell_template` SET `script_name` = 'spell_rivendare_raise_dead'
WHERE `entry` BETWEEN 17475 AND 17480;
-- End of migration.
END IF;
END??
DELIMITER ;
CALL add_migration();
DROP PROCEDURE IF EXISTS add_migration;
