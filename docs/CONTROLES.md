# Mod de Accesibilidad GTA 2 — Controles (Español)

## Idioma
- **`Shift + L`** — Alternar entre **Español** e **Inglés** en cualquier momento (menús, pausa o partida). Al arrancar coincide automáticamente con el idioma de GTA 2.

## Objetivo inteligente de misión
- **`O`** — Fija el objetivo activo de misión más cercano, o anuncia su distancia, dirección cardinal y altura (`arriba` / `abajo`) en tiempo real.
- **`Shift + O`** — Cicla entre varios objetivos de misión activos a la vez (redirige Auto-Walk / Auto-Drive al instante si está activo).

## Escáner global de objetos (todo el mapa)
- **`Shift + ,` / `Shift + .`** — Cambiar categoría del escáner:
  - `Todos`
  - `Objetivos` (flechas activas del radar)
  - `Teléfonos`
  - `Armas y objetos`
  - `Vehículos` (incluye trenes de pasajeros con estado real: `Tren, detenido, abordable` / `Tren, en movimiento`)
  - `Peatones`
  - `Edificios` (Guardar partida, talleres de pintura, bombas, minas, aceite y ametralladoras, grúas, desguaces, estaciones de tren, paradas de bus, iglesias, hospitales, comisarías y lugares emblemáticos con barrio)
  - `Barrios`
- **`,` / `.`** — Ciclar entre elementos de la categoría. Al seleccionar un peatón o vehículo a tu alcance, el personaje gira y lo apunta automáticamente al instante (sin necesitar Auto-Walk).

## Navegación autónoma
- **`W`** — Activar o detener **Auto-Walk** (a pie) o **Auto-Drive** (en vehículo) hacia el objetivo seleccionado o fijado.
  - Al ir a un taller con Auto-Drive, cruza la bahía de largo y se detiene fuera del túnel en zona despejada para que las puertas queden libres.
  - Al ir a un tren abordable con Auto-Walk, se ajusta automáticamente al andén junto a la puerta.
- **`Shift + W`** — Cambiar perfil del piloto automático:
  - A pie: `Normal` / `Rápido`
  - En vehículo: `Normal` / `Rápido` / `Seguir`
- **`D`** *(en vehículo)* — Activar o desactivar modo **Atropellar** hacia el peatón u objetivo de misión a pie seleccionado.
- **Flechas de dirección (o Espacio en coche)** — Cancelar al instante y retomar el control manual.

## Combate, Autoapuntado y Cues Sonoros Estéreo
- **HitMarker global** — Siempre activo (con Auto-Aim encendido o apagado): doble chasquido metálico nítido cuando cualquier disparo o explosión impacta en un peatón o vehículo, más campanilla de confirmación al eliminarlo.
- **`F`** — Activar o desactivar **Autoapuntado continuo** (a pie y armas/torretas 360° de vehículo; sin necesitar Auto-Walk ni mantener disparo).
  - Al girar con `Izquierda` / `Derecha` con Auto-Aim activo, emite sonidos distintos según el destruible:
    - Peatón: blip orgánico agudo
    - Vehículo vacío: ping metálico grave resonante
    - Vehículo ocupado: ping metálico + timbre agudo
    - Objeto destruible de misión: toque hueco seco
    - Disparo multiobjetivo (armas de área/explosivas alcanzando 2+ blancos o coche ocupado): arpegio ascendente de 4 notas
- **`Shift + F`** — Cambiar filtro de Autoapuntado: `Enemigos` / `Objetivo fijado` / `Todos`.
- **`Shift + C`** — Activar o silenciar los cues sonoros estéreo.

## Trenes y avisos de puertas bloqueadas
- **Trenes:** suena una campanilla de estación y anuncia `"Tren detenido, abordable"` cuando un tren para cerca de ti a pie, y `"Tren detenido, puedes bajar"` en cada parada si viajas dentro.
- **Puertas bloqueadas:** si pulsas `Enter` en un coche detenido con muros u obstáculos tapando las puertas, anuncia `"Puertas bloqueadas, avanza o retrocede"`.

## Historial de mensajes por categorías (funciona en pausa)
- **`Shift + RePág` / `Shift + AvPág`** — Cambiar categoría (`Todo`, `Misiones`, `Alertas`, `Eventos`, `Botín`, `Navegación`).
- **`RePág` / `AvPág`** — Mensaje anterior / siguiente.
- **`Inicio` / `Fin`** — Mensaje más antiguo / más reciente.

## Lectura rápida de estado (HUD) y control de voz
- **`A`** — Munición del arma equipada
- **`S`** — Nivel de búsqueda policial
- **`H`** — Salud, blindaje e integridad del coche
- **`T`** — Temporizador y contador de misión activos
- **`M`** — Dinero, multiplicador y vidas
- **`G`** — Respeto actual de las bandas
- **`V`** — Resumen rápido (a pie/coche, zona, coordenadas, piloto automático y estado del Auto-Aim)
- **`Retroceso`** — Silenciar la voz al instante (funciona en pausa)
- **`Shift + D`** — Guardar instantánea diagnóstica completa en `gta2_access.log`
