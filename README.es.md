# Mod de Accesibilidad para GTA 2 (Lector de Pantalla + Audio 3D)

[Read in English](README.md) · [Guía completa de controles (ES)](docs/CONTROLES.md) · [Full Controls Reference (EN)](docs/CONTROLS.md)

Un mod completo de accesibilidad en C++17 (sin dependencias externas de compilación) para **Grand Theft Auto 2 (Rockstar Classics gratuito v9.60)**, diseñado para que jugadores ciegos y con baja visión puedan disfrutar de GTA 2 de principio a fin: menús, exploración libre, misiones, conducción, trenes, talleres y combate.

Se carga de forma transparente como un proxy `dplayx.dll` de 32 bits junto a `gta2.exe`, habla mediante **Tolk** (NVDA, JAWS, System Access, SuperNova, con respaldo automático SAPI 5 de Windows) y sintetiza cues sonoros estéreo a 44.1 kHz con baja latencia mediante WinMM.

## Principios de diseño

- **Accesibilidad fiel al juego para un jugador:** conserva las reglas, la física 3D, las comprobaciones reales de línea de visión y la progresión original de GTA 2, traduciendo la navegación, el combate y el HUD en voz y señales estéreo claras.
- **Instalación limpia y 100 % reversible:** no modifica ningún archivo original de GTA 2; basta con borrar los archivos DLL añadidos para dejar el juego intacto.
- **Pensado para lectores de pantalla:** mensajes claros con historial en 6 categorías, cambio instantáneo de idioma (`Shift + L`) y silencio inmediato con `Retroceso`.

---

## Características principales

### Lectura completa de interfaz y localización bilingüe (ES / EN)
- **Detección automática de idioma + cambio en vivo:** detecta el idioma activo de GTA 2 al arrancar y permite alternar al instante entre **Español** e **Inglés** en cualquier momento (menús, pausa o partida) con **`Shift + L`**.
- **Cobertura total de menús y HUD:** menús principales, opciones dinámicas, escritura de nombre, video de introducción, pausa/salida, diálogos de misión, carteles centrales (`¡MALGASTADO!`, `¡ATRAPADO!`, `¡TRABAJO CUMPLIDO!`), avisos inferiores, recogidas, barrios, cambios de arma, nivel de búsqueda, alertas progresivas de daño del vehículo y temporizadores/contadores.
- **Historial de mensajes en 6 categorías:** consulta mensajes pasados incluso en pausa (`Todo`, `Misiones`, `Alertas`, `Eventos`, `Botín`, `Navegación`).

### Escáner global de todo el mapa, trenes y objetivos inteligentes
- **8 categorías sin delimitador de barrio:** `Todos`, `Objetivos`, `Teléfonos`, `Armas y objetos`, `Vehículos`, `Peatones`, `Edificios` y `Barrios` — con filtrado de alcanzabilidad 3D y desambiguación por barrio para todos los talleres (`Pintura`, `Bombas`, `Minas`, `Aceite`, `Ametralladoras`), grúas, desguaces, estaciones de tren, paradas de autobús, hospitales, iglesias, comisarías y puntos de guardado.
- **Trenes de pasajeros en vivo:** los vagones abordables son visibles en `Vehículos` con estado real (`Tren, detenido, abordable` o `Tren, en movimiento`). Emite una campanilla de estación y avisa al detenerse cerca de ti a pie o al parar mientras viajas a bordo.
- **Botón inteligente de objetivo (`O` / `Shift + O`):** fija el objetivo activo de misión, cicla entre varios objetivos simultáneos y anuncia distancia, dirección cardinal y altura (`arriba` / `abajo`).

### Navegación autónoma 3D (Auto-Walk y Auto-Drive)
- **Auto-Walk 3D A\* (`W` a pie):** usa las colisiones 3D nativas de GTA 2 en rampas, escaleras, puentes y pasos elevados. Incluye perfiles `Normal` y `Rápido` (`Shift + W`), salto proactivo de vehículos, recuperación anti-atasco y ajuste al andén para abordar trenes.
- **Auto-Drive 3D en vehículos (`W` en coche):** respeta carriles y curvas, esquiva tráfico y peatones, cuenta con perfiles `Normal` / `Rápido` / `Seguir` (`Shift + W`) y modo **Atropellar** (`D`).
- **Paso completo por talleres y aviso de puertas bloqueadas:** al ir a cualquier taller con `Auto-Drive`, cruza automáticamente el túnel estrecho de 1 bloque y se detiene ya fuera en zona abierta. Si pulsas `Enter` en un coche detenido con ambas puertas bloqueadas por muros u obstáculos, avisa al instante **"Puertas bloqueadas, avanza o retrocede"**.
- **Brújula continua suavizada:** anuncia cambios de punto cardinal a pie o en coche, silenciada automáticamente durante el combate activo.

### Autoapuntado continuo, apuntado inmediato en búferes y HitMarker global
- **Apuntado instantáneo desde el escáner (`,` / `.`):** al seleccionar cualquier peatón o vehículo a tu alcance con `,` o `.`, el personaje (o la torreta del vehículo) gira y apunta automáticamente hacia él sin necesidad de pulsar Auto-Walk.
- **Autoapuntado continuo (`F` / `Shift + F`):** rastrea blancos en alcance y línea de visión 3D nativa sin requerir Auto-Walk ni mantener disparo. Soporta armas a pie, torretas 360° (Tanque, Jeep armado, Camión de bomberos), ametralladoras de coche y radar trasero para Minas/Aceite.
- **Barrido axial con sonidos por tipo de destruible:** al girar sobre tu eje (`Izquierda` / `Derecha`) con Auto-Aim activo, distingue con sonidos dedicados a peatones, vehículos vacíos, vehículos ocupados, objetos destruibles de misión y dispara un arpegio ascendente de 4 notas cuando un arma de área impactará a 2 o más blancos.
- **HitMarker global y confirmación de baja:** activo tanto con Auto-Aim encendido como apagado — cada disparo o explosión que dañe a un peatón o vehículo emite un doble chasquido metálico nítido, más campanilla de baja, guardia anti-suicidio con explosivos (`Muy cerca`), aviso de coche en llamas (`¡Aléjate!`) y ping de suelta óptima para Granadas/Molotov.

---

## Controles rápidos

Consulta la guía completa en [docs/CONTROLES.md](docs/CONTROLES.md) (Español) o [docs/CONTROLS.md](docs/CONTROLS.md) (English).

| Tecla | Acción |
| :--- | :--- |
| **`Shift + L`** | Cambiar idioma (**Español / Inglés**) en cualquier momento |
| **`O` / `Shift + O`** | Fijar/consultar objetivo de misión / Ciclar objetivos simultáneos |
| **`Shift + ,` / `Shift + .`** | Cambiar categoría del escáner |
| **`,` / `.`** | Ciclar elementos (apunta automáticamente a peatones y vehículos a tiro) |
| **`W` / `Shift + W`** | Activar/detener Auto-Walk o Auto-Drive / Cambiar perfil |
| **`D`** (en vehículo) | Activar/desactivar modo Atropellar |
| **`F` / `Shift + F`** | Activar/desactivar Auto-Aim continuo / Cambiar filtro (`Enemigos` / `Objetivo fijado` / `Todos`) |
| **`Shift + C`** | Activar o silenciar los cues sonoros estéreo |
| **`RePág` / `AvPág` / `Inicio` / `Fin`** | Navegar el historial de mensajes (`Shift + RePág/AvPág` cambia categoría) |
| **`A` / `S` / `H` / `T` / `M` / `G` / `V`** | Estado rápido: Munición / Búsqueda / Salud / Tiempo / Dinero / Bandas / Resumen |
| **`Retroceso`** | Silenciar voz al instante |
| **`Shift + D`** | Guardar instantánea diagnóstica en `gta2_access.log` |

---

## Instalación (Jugadores)

1. Obtén **Grand Theft Auto 2 (Rockstar Classics gratuito v9.60)**.
2. Descarga la última versión (`GTA2_Accessibility_Mod_v1.0.0.zip`) desde la [página de Releases de GitHub](https://github.com/Cyrax2001/gta2-accessibility-mod/releases/latest).
3. Extrae todos los archivos DLL del ZIP (**`dplayx.dll`**, **`Tolk.dll`**, **`nvdaControllerClient32.dll`**, **`SAAPI32.dll`** y **`dolapi32.dll`**) en la misma carpeta donde está `gta2.exe`.
   - El soporte directo para **NVDA, JAWS, System Access, Dolphin SuperNova** y el respaldo automático por **SAPI 5 de Windows** vienen listos sin descargas adicionales de lectores de pantalla.
4. *(Recomendado en Windows 10/11)* Coloca las DLLs DirectX 7 de 32 bits de [dgVoodoo 2](http://dege.freeweb.hu/) (`DDraw.dll`, `D3DImm.dll`, `dgVoodoo.conf`) junto a `gta2.exe` para compatibilidad gráfica moderna.
5. Inicia `gta2.exe` normalmente. Cada sesión guarda un registro de diagnóstico en `gta2_access.log` (con 2 copias rotativas).

### Desinstalación
Elimina `dplayx.dll`, `Tolk.dll`, `nvdaControllerClient32.dll`, `SAAPI32.dll` y `dolapi32.dll` (y opcionalmente `gta2_access*.log`) de tu carpeta de GTA 2. Nunca se modifica ningún archivo original del juego.

---

## Compilación desde código fuente

GTA 2 es un ejecutable **Windows de 32 bits (x86)**; `dplayx.dll` debe compilarse en **x86** con CRT estático (`/MT`).

### Opción 1: Script de PowerShell (`clang-cl` + `xwin-x86`, o MSVC x86)
```powershell
.\scripts\build.ps1
```
Genera `build\dplayx.dll`. Para crear el paquete ZIP de distribución (incluyendo los DLLs opcionales que coloques en `redist\`):
```powershell
.\scripts\package.ps1
```

### Opción 2: CMake + Visual Studio (Win32)
```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
```

---

## Arquitectura, créditos y licencia

- Documentación técnica: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)
- Licencia: **[MIT](LICENSE)**
- Los paquetes de Release incluyen bibliotecas open-source de 32 bits para lectores de pantalla (`Tolk.dll`, `nvdaControllerClient32.dll`, `SAAPI32.dll`, `dolapi32.dll`) bajo sus respectivas licencias — consulta [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
- Grand Theft Auto 2 es © Rockstar Games / DMA Design. Este proyecto es un mod comunitario no oficial de accesibilidad y no contiene archivos propietarios del juego ni binarios de terceros en el repositorio.
