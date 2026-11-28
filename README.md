# AzerothCore: Módulo Character Form (mod-character-form)

Este módulo para **AzerothCore (WotLK 3.3.5a)** permite a los jugadores activar o desactivar una forma de personaje basada en un `displayId` de NPC o modelo y elegirla desde un menú numerado o por ID, manteniendo la selección persistente en la base de datos de personajes y coexistiendo con `mod-druid-forms`, `mod-druid-forms-scales` y `mod-character-scale`.

## Características Principales

- **Activación y desactivación por personaje:** Control independiente mediante `.character_form on` y `.character_form off`.
- **Menú numerado y selección por ID:** Lista numerada desde el archivo de configuración (`ID:Etiqueta` o `ID:"Etiqueta"`) o asignación directa con `.character_form id <displayId>`.
- **Persistencia completa:** Guarda el estado (`enabled`) y el `display_id` en la tabla `character_form_selections` de `acore_characters`.
- **Coexistencia limpia:** Cede durante formas metamórficas de Druida (`mod-druid-forms`), no altera las escalas gestionadas por `mod-character-scale` ni `mod-druid-forms-scales`, y reaplica la forma al finalizar auras como *Ghost Wolf* o *Metamorphosis*.

## Comandos

- `.character_form` — Muestra el estado actual y las opciones configuradas.
- `.character_form <numero>` — Selecciona la opción del menú y activa la forma.
- `.character_form id <displayId>` — Asigna un `displayId` directamente y activa la forma.
- `.character_form on` / `.character_form off` — Activa o desactiva la forma para el personaje.

---

## Apoyo
Si este módulo te ha sido de utilidad y deseas apoyar el desarrollo de más herramientas de open-source, puedes invitarme un café:
☕ [buymeacoffee.com/foliaprintempo](https://buymeacoffee.com/foliaprintempo)
