DROP PROCEDURE IF EXISTS add_migration;
DELIMITER ??
CREATE PROCEDURE `add_migration`()
BEGIN
DECLARE v INT DEFAULT 1;
SET v = (SELECT COUNT(*) FROM `migrations` WHERE `id`='20261204000000');
IF v = 0 THEN
INSERT INTO `migrations` VALUES ('20261204000000');
-- Add your query below.
-- Quests done at an NPC that bots do themselves (PlayerBots/Shared/QuestActs), user 2026-12-04.
CREATE TABLE IF NOT EXISTS `custom_bot_quest_act` (
  `quest` MEDIUMINT UNSIGNED NOT NULL COMMENT 'quest_template.entry',
  `npc_entry` MEDIUMINT UNSIGNED NOT NULL COMMENT 'creature_template.entry of the NPC',
  `text_emote` SMALLINT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'TEXTEMOTE_* done at the NPC, 0 = none',
  `talk_credit` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1 = a gossip option gives the credit: given once the NPC talks',
  `comment` VARCHAR(255) NOT NULL DEFAULT '',
  PRIMARY KEY (`quest`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8 COMMENT='bot quest acts at an NPC';
INSERT IGNORE INTO `custom_bot_quest_act` (`quest`, `npc_entry`, `text_emote`, `talk_credit`, `comment`) VALUES
(5929, 11956, 0, 1, 'Great Bear Spirit (druid, Alliance): gossip_scripts 3884'),
(5930, 11956, 0, 1, 'Great Bear Spirit (druid, Horde): gossip_scripts 3885'),
(6001, 12144, 0, 1, 'Body and Heart (druid, Alliance): Lunaclaw Spirit, gossip_scripts 386201'),
(6002, 12144, 0, 1, 'Body and Heart (druid, Horde): Lunaclaw Spirit, gossip_scripts 386202'),
(2460, 3401, 78, 0, 'The Shattered Salute (rogue): /salute at Shenthul, creature_ai_events 340101'),
(2608, 7207, 61, 0, 'The Touch of Zanzil (rogue): /lay before Doc Mixilpixil, event script 2608'),
(1950, 6626, 7, 1, 'Get the Scoop (mage): /beckon turns Plucky human, then his gossip (npc_plucky_johnson)');
-- End of migration.
END IF;
END??
DELIMITER ;
CALL add_migration();
DROP PROCEDURE IF EXISTS add_migration;
