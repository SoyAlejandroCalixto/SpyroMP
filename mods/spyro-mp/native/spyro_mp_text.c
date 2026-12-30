/* mods/spyro-mp/native/spyro_mp_text.c - see spyro_mp_text.h. */
#include "spyro_mp_text.h"

#include <stdatomic.h>
#include <stddef.h>
#include <string.h>

static const struct { const char* en; const char* es; } TABLE[] = {
    /* pause menu */
    { "PAUSE",          "PAUSA" },
    { "Continue",       "Continuar" },
    { "Guidebook",      "Libro guía" },
    { "Character",      "Personaje" },
    { "Save Game",      "Guardar partida" },
    { "Exit Level",     "Salir del nivel" },
    { "Exit Game",      "Salir del juego" },
    { "Exit the game?", "¿Salir del juego?" },
    { "Progress since the last save is lost.", "Se pierde lo no guardado." },
    { "> Yes <      No  ", "> Sí <      No  " },
    { "  Yes      > No <", "  Sí      > No <" },
    /* character */
    { "CHARACTER",      "PERSONAJE" },
    { "Turn on a character's mod in Room Setup, under Mods, to find it here.",
      "Activa el mod de un personaje en Sala, en Mods, y aparecerá aquí." },
    { "It only changes how you look.", "Solo cambia tu aspecto." },
    { "It has its own moves.", "Tiene sus propios movimientos." },
    { "The host has turned off its own moves.", "El anfitrión ha quitado sus movimientos propios." },
    { "Whoever does not have this character sees you as Spyro.", "Quien no tenga este personaje te ve como Spyro." },
    { "Back to return", "Atrás: volver" },
    { "Confirm to choose\nBack to return", "Confirmar: elegir\nAtrás: volver" },
    /* saving */
    { "SAVING...",      "GUARDANDO..." },
    { "GAME SAVED",     "PARTIDA GUARDADA" },
    { "Confirm to continue", "Confirma para continuar" },
    { "UNABLE TO SAVE GAME", "NO SE PUDO GUARDAR" },
    { "Confirm to retry   Back to return", "Confirmar: reintentar   Atrás: volver" },
    { "Overwrite file %d?", "¿Sobrescribir archivo %d?" },
    { "SAVE GAME",      "GUARDAR PARTIDA" },
    { "Empty",          "Vacío" },
    { "Unreadable",     "Ilegible" },
    { "Saved game",     "Partida guardada" },
    { "%s File %d    %s", "%s Archivo %d    %s" },
    { "Confirm to select   Back to return", "Confirmar: elegir   Atrás: volver" },
    /* guidebook */
    { "GUIDEBOOK",      "LIBRO GUÍA" },
    { "Summer Forest",  "Bosque Verano" },
    { "Autumn Plains",  "Llan. Otoñales" },
    { "Winter Tundra",  "Tundra Invernal" },
    { "Gems %d      Orbs %d      Talismans %d", "Joyas %d      Esferas %d      Talismanes %d" },
    { "Level",          "Nivel" },
    { "Done",           "Hecho" },
    { "Gems",           "Joyas" },
    { "Orbs",           "Esferas" },
    { "Talisman",       "Talismán" },
    { "Change world",   "Cambiar mundo" },
    { "Back",           "Volver" },
    /* players and chat */
    { "PLAYERS",        "JUGADORES" },
    { "Host",           "Anfitrión" },
    { "Title screen",   "Pantalla de título" },
    { "Loading",        "Cargando" },
    { "Room chat",      "Chat de la sala" },
    { "Check the 200-character limit or wait before sending again.",
      "Revisa el límite de 200 caracteres o espera antes de volver a enviar." },
    { "Waiting for teammates", "Esperando a los demás" },
    { "Cheats",         "Trucos" },
    /* title screen */
    { "Room Setup",     "Sala" },
    { "Settings",       "Ajustes" },
    { "NEW GAME",       "NUEVA PARTIDA" },
    { "LOAD GAME",      "CARGAR PARTIDA" },
    { "JOIN TO SERVER", "ENTRAR EN SALA" },
    { "TO RETRY",       "REPETIR" },
    { "TO RETURN",      "VOLVER" },
    { "LOADING...",     "CARGANDO..." },
    { "UNABLE TO LOAD SAVE DATA", "NO SE PUDO CARGAR" },
    { "WAITING FOR HOST...", "ESPERANDO AL ANFITRIÓN..." },
    { "DOWNLOADING MODS %d/%d", "DESCARGANDO MODS %d/%d" },
    { "THIS ROOM USES MODS", "ESTA SALA USA MODS" },
    { "AND %d MORE",    "Y %d MÁS" },
    { "DOWNLOAD",       "DESCARGAR" },
    { "The host changed the mods of the room. Join again to use them", "El anfitrión ha cambiado los mods de la sala. Vuelve a entrar para usarlos" },
    { "UNABLE TO JOIN SERVER", "NO SE PUDO ENTRAR" },
    { "FILE %d   %s",   "ARCHIVO %d   %s" },
    { "SAVED GAME",     "PARTIDA GUARDADA" },
    { "EMPTY",          "VACÍO" },
    { "UNREADABLE",     "ILEGIBLE" },
    /* room notices */
    { "The room key needs at least 3 letters or numbers", "La clave de sala necesita al menos 3 letras o números" },
    { "Someone is already using that room key. Try another one", "Esa clave de sala ya está en uso. Prueba con otra" },
    { "Can't reach the room service. Trying again...", "No se puede contactar con el servicio de salas. Reintentando..." },
    { "Room open! Your friends can join with the key ", "Sala abierta. Tus amigos pueden entrar con la clave " },
    { "Room open! Your friends can join now", "Sala abierta. Tus amigos ya pueden entrar" },
    { "No open room with the key ", "No hay ninguna sala abierta con la clave " },
    { ". Still looking...", ". Sigo buscando..." },
    { "The host closed the room", "El anfitrión cerró la sala" },
    { "That room is full", "Esa sala está llena" },
    { "You and the host have different versions of the mod", "Tú y el anfitrión tenéis versiones distintas del mod" },
    { "Lost the connection to the host", "Se perdió la conexión con el anfitrión" },
    { "Found the room, but its host doesn't answer. If it stays like this, host the room yourself",
      "La sala existe, pero su anfitrión no responde. Si sigue así, abre tú la sala" },
    { "Couldn't open the room. Is another game already hosting on this PC?",
      "No se pudo abrir la sala. Puede que otro juego ya tenga una abierta en este PC" },
    { "The host needs the latest version of the game, or to turn off a VPN",
      "El anfitrión necesita la última versión del juego, o apagar una VPN" },
    { "Couldn't find the host. Check the address", "No se encontró al anfitrión. Revisa la dirección" },
    { " joined",        " ha entrado" },
    { " left",          " ha salido" },
    { "Connecting...",  "Conectando..." },
    { "Not connected",  "Sin conexión" },
    { "Not connected. Use Join to Server on the title screen", "Sin conexión. Usa Entrar en sala en la pantalla de título" },
    /* chat commands */
    { "The host has disabled Complete Cmd.", "El anfitrión ha desactivado /complete." },
    { "The host has disabled /speed.", "El anfitrión ha desactivado /speed." },
    { "The host has disabled /ff.", "El anfitrión ha desactivado /ff." },
    { "The host has disabled /fc.", "El anfitrión ha desactivado /fc." },
    { "The host has disabled /tp.", "El anfitrión ha desactivado /tp." },
    { "Wait for the level to load.", "Espera a que cargue el nivel." },
    { "No matching collectibles in this level.", "No hay nada de eso en este nivel." },
    { "Gem map incomplete. Try re-entering the level.", "Faltan joyas por localizar. Sal del nivel y vuelve a entrar." },
    { "Finish the current attempt first.", "Termina antes el intento actual." },
    { "Level collectibles complete.", "Nivel completado: joyas y esferas." },
    { "All level gems collected.", "Todas las joyas del nivel conseguidas." },
    { "All level orbs collected.", "Todas las esferas del nivel conseguidas." },
    { "Use /speed 0.1 to 10. Reset with /speed 1.", "Usa /speed de 0.1 a 10. Vuelve a lo normal con /speed 1." },
    { "Speed %.4gx",    "Velocidad %.4gx" },
    { "Free flight on. D-pad moves, Cross rises, Square sinks, R1 is faster. /ff again to land.",
      "Vuelo libre activado. Cruceta: mover, Equis: subir, Cuadrado: bajar, R1: más rápido. Otra vez /ff para aterrizar." },
    { "Free flight off.", "Vuelo libre desactivado." },
    { "Free camera off.", "Cámara libre desactivada." },
    { "The camera is not available now.", "La cámara no está disponible ahora." },
    { "Free camera on. WASD or left stick moves, mouse or right stick looks, Space or R1 rises, Shift or L1 sinks. /fc again to return.",
      "Cámara libre activada. WASD o stick izquierdo: mover, ratón o stick derecho: mirar, Espacio o R1: subir, Mayús o L1: bajar. Otra vez /fc para volver." },
    { "Use unique names in this level. /tp NAME, /tp NAME NAME or /tp *",
      "Usa nombres únicos en este nivel. /tp NOMBRE, /tp NOMBRE NOMBRE o /tp *" },
    { "Teleported.",    "Teletransportado." },
    { "Teleport requested.", "Teletransporte pedido." },
    { "Could not queue teleport.", "No se pudo pedir el teletransporte." },
};

static atomic_int s_spanish;

void spyro_mp_set_spanish(int on) { atomic_store(&s_spanish, on != 0); }

int spyro_mp_spanish(void) { return atomic_load(&s_spanish); }

const char* spyro_mp_tr(const char* english) {
    if (!spyro_mp_spanish()) return english;
    for (size_t i = 0; i < sizeof TABLE / sizeof TABLE[0]; ++i)
        if (strcmp(TABLE[i].en, english) == 0) return TABLE[i].es;
    return english;
}

/* The disc writes an accent after its letter: @a or @b (over a narrow letter)
 * an acute, @t a tilde, @u a diaeresis, in capitals after a capital. @? and @!
 * are the opening marks. UTF-8 is never longer than that. */
void spyro_mp_disc_text(char* s) {
    static const struct { char letter, mark; const char* utf8; } MARK[] = {
        { 'a', 'a', "á" }, { 'e', 'a', "é" }, { 'i', 'b', "í" }, { 'o', 'a', "ó" }, { 'u', 'a', "ú" },
        { 'A', 'A', "Á" }, { 'E', 'A', "É" }, { 'I', 'B', "Í" }, { 'O', 'A', "Ó" }, { 'U', 'A', "Ú" },
        { 'n', 't', "ñ" }, { 'N', 'T', "Ñ" }, { 'u', 'u', "ü" }, { 'U', 'U', "Ü" },
    };
    char* out = s;
    const char* const start = s;
    while (*s) {
        if (*s != '@' || !s[1]) { *out++ = *s++; continue; }
        const char* mark = s[1] == '?' ? "¿" : s[1] == '!' ? "¡" : NULL;
        for (size_t i = 0; !mark && out > start && i < sizeof MARK / sizeof MARK[0]; ++i)
            if (MARK[i].letter == out[-1] && MARK[i].mark == s[1]) { mark = MARK[i].utf8; --out; }
        s += 2;
        if (mark) { *out++ = mark[0]; *out++ = mark[1]; }
    }
    *out = 0;
}
