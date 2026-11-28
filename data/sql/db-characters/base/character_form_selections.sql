CREATE TABLE IF NOT EXISTS `character_form_selections` (
    `guid` INT UNSIGNED NOT NULL COMMENT 'GUID del jugador',
    `enabled` TINYINT UNSIGNED NOT NULL DEFAULT 0 COMMENT '1 = activo, 0 = desactivado',
    `display_id` INT UNSIGNED NOT NULL DEFAULT 0 COMMENT 'DisplayID del NPC o modelo seleccionado',
    PRIMARY KEY (`guid`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COMMENT='Guarda la forma de personaje (NPC/displayId) y su estado por GUID';
