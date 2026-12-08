#include "core/text/localization.h"

#include <windows.h>

#include <atomic>
#include <initializer_list>
#include <unordered_map>

namespace uf::core {
namespace {

std::atomic<Language> g_language{ Language::English };

const std::unordered_map<std::wstring_view, const wchar_t*> kSpanish{
    // Window chrome, sidebar and status bar.
    { L"Home", L"Inicio" },
    { L"Desktop", L"Escritorio" },
    { L"Downloads", L"Descargas" },
    { L"Documents", L"Documentos" },
    { L"Pictures", L"Imágenes" },
    { L"Music", L"Música" },
    { L"Videos", L"Vídeos" },
    { L"PLACES", L"LUGARES" },
    { L"FAVORITES", L"FAVORITOS" },
    { L"DRIVES", L"UNIDADES" },
    { L"NETWORK", L"RED" },
    { L"Network", L"Red" },
    { L"Scanning the network\u2026", L"Buscando en la red\u2026" },
    { L"No network servers found.", L"No se han encontrado servidores de red." },
    { L"Not available", L"No disponible" },
    { L"{} free", L"{} libres" },
    { L"Filter this folder", L"Filtrar esta carpeta" },
    { L"Search this folder and subfolders", L"Buscar en esta carpeta y sus subcarpetas" },
    { L"Search inside this archive", L"Buscar dentro de este archivo comprimido" },
    { L"Search this archive", L"Buscar en este archivo comprimido" },
    { L"Search file contents", L"Buscar en el contenido" },
    { L"Content search is on. Text files up to 1 MB are scanned.",
      L"La búsqueda en contenido está activada. Se analizan archivos de texto de hasta 1 MB." },
    { L"Content search is off. Names and paths are matched.",
      L"La búsqueda en contenido está desactivada. Solo se comparan nombres y rutas." },
    { L"Search subfolders", L"Buscar en las subcarpetas" },
    { L"Exit search", L"Salir de la búsqueda" },
    { L"Searching subfolders…", L"Buscando en las subcarpetas…" },
    { L"1 result for \"{}\"", L"1 resultado de \"{}\"" },
    { L"{} results for \"{}\"", L"{} resultados de \"{}\"" },
    { L"Showing the first {} results for \"{}\"",
      L"Mostrando los primeros {} resultados de \"{}\"" },
    { L"No results for \"{}\"", L"Sin resultados de \"{}\"" },
    { L"Try a different word or search another folder.",
      L"Prueba otra palabra o busca en otra carpeta." },
    { L"Exit search to rename items.", L"Sal de la búsqueda para cambiar el nombre." },
    { L"Exit search to rename multiple items.",
      L"Sal de la búsqueda para cambiar el nombre de varios elementos." },
    { L"Exit search to paste items.", L"Sal de la búsqueda para pegar elementos." },
    { L"Exit search to create items.", L"Sal de la búsqueda para crear elementos." },
    { L"Select a folder", L"Selecciona una carpeta" },
    { L"New tab", L"Nueva pestaña" },
    { L"Split view", L"Vista dividida" },
    { L"Close split view", L"Cerrar vista dividida" },
    { L"Split view on. Click a pane to work in it.",
      L"Vista dividida activada. Haz clic en un panel para trabajar en él." },
    { L"Split view off.", L"Vista dividida desactivada." },
    { L"Reading folder…", L"Leyendo carpeta…" },
    { L"This folder is empty", L"Esta carpeta está vacía" },
    { L"There are no visible items here.", L"No hay elementos visibles aquí." },
    { L"This folder can't be opened", L"No se puede abrir esta carpeta" },
    { L"No items match your filter", L"Ningún elemento coincide con el filtro" },
    { L"Try a different word or clear the filter.", L"Prueba otra palabra o borra el filtro." },
    { L"Try again", L"Reintentar" },
    { L"Load more", L"Cargar más" },
    { L"Today, {}", L"Hoy, {}" },
    { L"Yesterday, {}", L"Ayer, {}" },
    { L"Name", L"Nombre" },
    { L"Type", L"Tipo" },
    { L"Size", L"Tamaño" },
    { L"Date modified", L"Fecha de modificación" },

    // Item counts and status bar.
    { L"1 item", L"1 elemento" },
    { L"{} items", L"{} elementos" },
    { L"1 item selected", L"1 elemento seleccionado" },
    { L"{} items selected", L"{} elementos seleccionados" },
    { L"1 folder", L"1 carpeta" },
    { L"{} folders", L"{} carpetas" },
    { L"1 file", L"1 archivo" },
    { L"{} files", L"{} archivos" },
    { L"total size", L"tamaño total" },
    { L"Selection summary", L"Resumen de la selección" },
    { L"Filtered: {} of 1 item", L"Filtrado: {} de 1 elemento" },
    { L"Filtered: {} of {} items", L"Filtrado: {} de {} elementos" },

    // Quick Look.
    { L"Loading preview…", L"Cargando vista previa…" },
    { L"No preview available.", L"No hay vista previa disponible." },
    { L"This preview could not be shown.", L"No se pudo mostrar la vista previa." },
    { L"Space / Esc to close", L"Espacio / Esc para cerrar" },

    // Appearance menu.
    { L"APPEARANCE", L"APARIENCIA" },
    { L"Use system theme", L"Usar el tema del sistema" },
    { L"Light theme", L"Tema claro" },
    { L"Dark theme", L"Tema oscuro" },
    { L"CONTENT", L"CONTENIDO" },
    { L"Show hidden items", L"Mostrar elementos ocultos" },
    { L"Show protected system items", L"Mostrar elementos protegidos del sistema" },
    { L"SORTING", L"ORDENACIÓN" },
    { L"Folders before files", L"Carpetas antes que archivos" },
    { L"Open settings folder", L"Abrir carpeta de ajustes" },
    { L"Open releases page", L"Abrir la p\u00E1gina de versiones" },
    { L"LANGUAGE", L"IDIOMA" },
    { L"System language", L"Idioma del sistema" },
    { L"English", L"Inglés" },
    { L"Language changed.", L"Idioma cambiado." },
    { L"Unforgettable 0.2.0  ·  native Windows", L"Unforgettable 0.2.0  ·  Windows nativo" },

    // Context and background menus.
    { L"FOLDER", L"CARPETA" },
    { L"SEARCH RESULTS", L"RESULTADOS DE BÚSQUEDA" },
    { L"ARCHIVE", L"ZIP" },
    { L"Open folder", L"Abrir carpeta" },
    { L"Open containing folder", L"Abrir carpeta contenedora" },
    { L"Open archive", L"Abrir archivo comprimido" },
    { L"Open file", L"Abrir archivo" },
    { L"Quick Look", L"Vista rápida" },
    { L"Open in new tab", L"Abrir en una pestaña nueva" },
    { L"Open in split view", L"Abrir en vista dividida" },
    { L"Open with…", L"Abrir con…" },
    { L"Extract next to archive", L"Extraer junto al archivo" },
    { L"Extract all", L"Extraer todo" },
    { L"Extract all to…", L"Extraer todo en…" },
    { L"Extract to…", L"Extraer en…" },
    { L"Extract here", L"Extraer aquí" },
    { L"Select a destination folder", L"Elige una carpeta de destino" },
    { L"Copy path", L"Copiar ruta" },
    { L"Copy paths", L"Copiar rutas" },
    { L"Copy folder path", L"Copiar ruta de la carpeta" },
    { L"Show in Explorer", L"Mostrar en el Explorador" },
    { L"Show folder in Explorer", L"Mostrar carpeta en el Explorador" },
    { L"Add to favorites", L"Añadir a favoritos" },
    { L"Remove from favorites", L"Quitar de favoritos" },
    { L"Add current folder to favorites", L"Añadir la carpeta actual a favoritos" },
    { L"Cut", L"Cortar" },
    { L"Copy", L"Copiar" },
    { L"Paste", L"Pegar" },
    { L"Rename", L"Cambiar nombre" },
    { L"Batch rename…", L"Cambiar varios nombres…" },
    { L"Delete", L"Eliminar" },
    { L"Delete permanently", L"Eliminar permanentemente" },
    { L"Create shortcut", L"Crear acceso directo" },
    { L"Properties", L"Propiedades" },
    { L"Refresh", L"Actualizar" },
    { L"Open in new window", L"Abrir en una ventana nueva" },
    { L"Close tab", L"Cerrar pesta\u00F1a" },
    { L"Close other tabs", L"Cerrar las dem\u00E1s pesta\u00F1as" },
    { L"Close tabs to the right", L"Cerrar las pesta\u00F1as de la derecha" },
    { L"Duplicate tab", L"Duplicar pesta\u00F1a" },
    { L"New folder", L"Nueva carpeta" },
    { L"New folder ({})", L"Nueva carpeta ({})" },
    { L"New text file", L"Nuevo archivo de texto" },
    { L"New text document.txt", L"Nuevo documento de texto.txt" },
    { L"New text document ({}).txt", L"Nuevo documento de texto ({}).txt" },
    { L"{} - Shortcut", L"{} - Acceso directo" },
    { L"{} - Shortcut ({})", L"{} - Acceso directo ({})" },
    { L"{} - Copy", L"{} - Copia" },
    { L"{} - Copy ({})", L"{} - Copia ({})" },
    { L"Archive", L"Archivo comprimido" },

    // Dialogs and confirmations.
    { L"Cancel", L"Cancelar" },
    { L"OK", L"Aceptar" },
    { L"Move to Recycle Bin", L"Mover a la Papelera de reciclaje" },
    { L"This action can't be undone.", L"Esta acción no se puede deshacer." },
    { L"You can restore the items from the Recycle Bin.",
      L"Puedes restaurar los elementos desde la Papelera de reciclaje." },
    { L"Delete \"{}\" permanently?", L"¿Eliminar «{}» permanentemente?" },
    { L"Move \"{}\" to the Recycle Bin?", L"¿Mover «{}» a la Papelera de reciclaje?" },
    { L"Delete {} permanently?", L"¿Eliminar {} permanentemente?" },
    { L"Move {} to the Recycle Bin?", L"¿Mover {} a la Papelera de reciclaje?" },

    // Status messages.
    { L"1 item copied.", L"Se copió 1 elemento." },
    { L"{} items copied.", L"Se copiaron {} elementos." },
    { L"Copying 1 item…", L"Copiando 1 elemento…" },
    { L"Copying {} items…", L"Copiando {} elementos…" },
    { L"1 item moved.", L"Se movió 1 elemento." },
    { L"{} items moved.", L"Se movieron {} elementos." },
    { L"Moving 1 item…", L"Moviendo 1 elemento…" },
    { L"Moving {} items…", L"Moviendo {} elementos…" },
    { L"1 item cut.", L"Se cortó 1 elemento." },
    { L"{} items cut.", L"Se cortaron {} elementos." },
    { L"1 item deleted.", L"Se eliminó 1 elemento." },
    { L"{} items deleted.", L"Se eliminaron {} elementos." },
    { L"Deleting 1 item…", L"Eliminando 1 elemento…" },
    { L"Deleting {} items…", L"Eliminando {} elementos…" },
    { L"1 item moved to the Recycle Bin.", L"1 elemento movido a la Papelera de reciclaje." },
    { L"{} items moved to the Recycle Bin.",
      L"{} elementos movidos a la Papelera de reciclaje." },
    { L"Moving 1 item to the Recycle Bin…",
      L"Moviendo 1 elemento a la Papelera de reciclaje…" },
    { L"Moving {} items to the Recycle Bin…",
      L"Moviendo {} elementos a la Papelera de reciclaje…" },
    { L"1 item extracted.", L"Se extrajo 1 elemento." },
    { L"{} items extracted.", L"Se extrajeron {} elementos." },
    { L"Extracting 1 item…", L"Extrayendo 1 elemento…" },
    { L"Extracting {} items…", L"Extrayendo {} elementos…" },
    { L"Extracted {}.", L"Se extrajo {}." },
    { L"Extracting {}…", L"Extrayendo {}…" },
    { L"Extracting 1 item next to {}…", L"Extrayendo 1 elemento junto a {}…" },
    { L"Extracting {} items next to {}…", L"Extrayendo {} elementos junto a {}…" },
    { L"1 item renamed. Ctrl+Z to undo.",
      L"Se cambió el nombre de 1 elemento. Ctrl+Z para deshacer." },
    { L"{} items renamed. Ctrl+Z to undo.",
      L"Se cambió el nombre de {} elementos. Ctrl+Z para deshacer." },
    { L"Renamed to \"{}\".", L"Nombre cambiado a «{}»." },
    { L"Renamed to \"{}\". Ctrl+Z to undo.",
      L"Nombre cambiado a «{}». Ctrl+Z para deshacer." },
    { L"Renamed {} of {} items. Ctrl+Z to undo.",
      L"Se cambió el nombre de {} de {} elementos. Ctrl+Z para deshacer." },
    { L"1 item renamed.", L"Se cambió el nombre de 1 elemento." },
    { L"{} items renamed.", L"Se cambió el nombre de {} elementos." },
    { L"Nothing to undo.", L"No hay nada que deshacer." },
    { L"Nothing to redo.", L"No hay nada que rehacer." },
    { L"Undid the rename.", L"Se deshizo el cambio de nombre." },
    { L"Redid the rename.", L"Se rehízo el cambio de nombre." },
    { L"Undid the rename of {}.", L"Se deshizo el cambio de nombre de {}." },
    { L"Redid the rename of {}.", L"Se rehízo el cambio de nombre de {}." },
    { L"No items were renamed.", L"No se cambió el nombre de ningún elemento." },
    { L"Added to favorites.", L"Añadido a favoritos." },
    { L"Removed from favorites.", L"Quitado de favoritos." },
    { L"Folder created.", L"Carpeta creada." },
    { L"Text file created.", L"Archivo de texto creado." },
    { L"Shortcut created.", L"Acceso directo creado." },
    { L"Folder path copied.", L"Ruta de la carpeta copiada." },
    { L"Path copied.", L"Ruta copiada." },
    { L"Paths copied.", L"Rutas copiadas." },
    { L"Operation cancelled.", L"Operación cancelada." },
    { L"The operation finished.", L"La operación ha terminado." },
    { L"The operation could not be completed.", L"No se pudo completar la operación." },
    { L"The background operation could not be started.",
      L"No se pudo iniciar la operación en segundo plano." },
    { L"The clipboard could not be updated.", L"No se pudo actualizar el portapapeles." },
    { L"The path could not be copied.", L"No se pudo copiar la ruta." },
    { L"The file could not be created.", L"No se pudo crear el archivo." },
    { L"The folder could not be created.", L"No se pudo crear la carpeta." },
    { L"The shortcut could not be created.", L"No se pudo crear el acceso directo." },
    { L"The items could not be copied.", L"No se pudieron copiar los elementos." },
    { L"The items could not be moved.", L"No se pudieron mover los elementos." },
    { L"The items could not be deleted.", L"No se pudieron eliminar los elementos." },
    { L"The items could not be extracted.", L"No se pudieron extraer los elementos." },
    { L"The items could not be renamed.",
      L"No se pudo cambiar el nombre de los elementos." },
    { L"Some items could not be renamed.",
      L"No se pudo cambiar el nombre de algunos elementos." },
    { L"The item could not be renamed.", L"No se pudo cambiar el nombre del elemento." },
    { L"The rename could not be undone.", L"No se pudo deshacer el cambio de nombre." },
    { L"The rename could not be redone.", L"No se pudo rehacer el cambio de nombre." },
    { L"The file could not be opened.", L"No se pudo abrir el archivo." },
    { L"The file could not be read.", L"No se pudo leer el archivo." },
    { L"The file size could not be read.", L"No se pudo leer el tamaño del archivo." },
    { L"This file is empty.", L"Este archivo está vacío." },
    { L"This image could not be decoded.", L"No se pudo decodificar esta imagen." },
    { L"The archive could not be extracted.", L"No se pudo extraer el archivo comprimido." },
    { L"The archive couldn't be opened. It may be damaged or not a ZIP file.",
      L"No se pudo abrir el archivo comprimido. Puede estar dañado o no ser un ZIP." },
    { L"The archive couldn't be read completely.",
      L"No se pudo leer el archivo comprimido por completo." },
    { L"The archive is no longer there.", L"El archivo comprimido ya no existe." },
    { L"The archive or destination is missing.",
      L"Falta el archivo comprimido o el destino." },
    { L"The archive path is empty.", L"La ruta del archivo comprimido está vacía." },
    { L"The archive's folder is no longer available.",
      L"La carpeta del archivo comprimido ya no está disponible." },
    { L"This folder isn't inside the archive.",
      L"Esta carpeta no está dentro del archivo comprimido." },
    { L"There are no items to extract.", L"No hay elementos que extraer." },
    { L"There are no items to process.", L"No hay elementos que procesar." },
    { L"The destination folder is missing.", L"Falta la carpeta de destino." },
    { L"The destination folder is no longer there.",
      L"La carpeta de destino ya no existe." },
    { L"The items are already in this folder.", L"Los elementos ya están en esta carpeta." },
    { L"There is nothing to paste.", L"No hay nada que pegar." },
    { L"\"{}\" is no longer available. Nothing was changed.",
      L"«{}» ya no está disponible. No se cambió nada." },
    { L"\"{}\" is no longer there.", L"«{}» ya no existe." },
    { L"\"{}\" already exists.", L"«{}» ya existe." },
    { L"A folder can't be moved into itself.",
      L"Una carpeta no se puede mover dentro de sí misma." },
    { L"Choose a different destination and try again.",
      L"Elige otro destino e inténtalo de nuevo." },
    { L"Some items could not be found.", L"No se encontraron algunos elementos." },
    { L"Some items in this folder could not be read.",
      L"No se pudieron leer algunos elementos de esta carpeta." },
    { L"That path is not valid.", L"Esa ruta no es válida." },
    { L"Explorer could not open this folder.",
      L"El Explorador no pudo abrir esta carpeta." },
    { L"Explorer could not show this item.",
      L"El Explorador no pudo mostrar este elemento." },
    { L"Properties could not be opened.", L"No se pudieron abrir las propiedades." },
    { L"The settings folder could not be opened.",
      L"No se pudo abrir la carpeta de ajustes." },
    { L"The releases page could not be opened.",
      L"No se pudo abrir la p\u00E1gina de versiones." },
    { L"A new window could not be opened.", L"No se pudo abrir una ventana nueva." },
    { L"The main window could not be created ({}).",
      L"No se pudo crear la ventana principal ({})." },
    { L"The window class could not be registered ({}).",
      L"No se pudo registrar la clase de ventana ({})." },
    { L"Unforgettable could not start.", L"No se pudo iniciar Unforgettable." },
    { L"Windows could not open \"{}\".", L"Windows no pudo abrir «{}»." },
    { L"Type a base name; Enter renames all selected items.",
      L"Escribe un nombre base; Intro cambia el nombre de todos los elementos seleccionados." },
    { L"Select a file or folder to preview.", L"Selecciona un archivo o una carpeta para previsualizar." },
    { L"Select an item to rename.", L"Selecciona un elemento para cambiarle el nombre." },

    // Archive operation guards.
    { L"Copying into an archive isn't supported yet.",
      L"Todavía no se puede copiar dentro de un archivo comprimido." },
    { L"Copy and cut aren't available inside archives. Use Extract here instead.",
      L"No se puede copiar ni cortar dentro de archivos comprimidos. Usa Extraer aquí." },
    { L"Pasting into an archive isn't supported yet.",
      L"Todavía no se puede pegar dentro de un archivo comprimido." },
    { L"New items can't be created inside an archive.",
      L"No se pueden crear elementos dentro de un archivo comprimido." },
    { L"Deleting inside an archive isn't supported. Extract the item first.",
      L"No se puede eliminar dentro de un archivo comprimido. Extrae el elemento primero." },
    { L"Renaming inside an archive isn't supported. Extract the item first.",
      L"No se puede cambiar el nombre dentro de un archivo comprimido. Extrae el elemento primero." },
    { L"Dragging out of an archive isn't supported yet. Use Extract next to archive.",
      L"Todavía no se puede arrastrar fuera de un archivo comprimido. Usa Extraer junto al archivo." },
    { L"Shortcuts can't be created inside an archive.",
      L"No se pueden crear accesos directos dentro de un archivo comprimido." },
    { L"Drag and drop is unavailable. {}",
      L"Arrastrar y soltar no está disponible. {}" },

    // System, validation and startup messages.
    { L"The item could not be found", L"No se encontró el elemento" },
    { L"The folder could not be found", L"No se encontró la carpeta" },
    { L"Access was denied", L"Acceso denegado" },
    { L"The folder handle is not valid", L"El identificador de carpeta no es válido" },
    { L"There is not enough memory", L"No hay suficiente memoria" },
    { L"The drive is not available", L"La unidad no está disponible" },
    { L"The drive is not ready", L"La unidad no está lista" },
    { L"The item is in use by another program", L"Otro programa está usando el elemento" },
    { L"The file already exists", L"El archivo ya existe" },
    { L"The path contains invalid characters", L"La ruta contiene caracteres no válidos" },
    { L"The path is not a folder", L"La ruta no es una carpeta" },
    { L"The path is too long", L"La ruta es demasiado larga" },
    { L"There is not enough space on the disk", L"No hay suficiente espacio en el disco" },
    { L"The disk is write-protected", L"El disco está protegido contra escritura" },
    { L"The network path could not be found", L"No se encontró la ruta de red" },
    { L"Network access was denied", L"Se denegó el acceso a la red" },
    { L"The operation was cancelled", L"La operación se canceló" },
    { L"The request was not valid", L"La solicitud no es válida" },
    { L"Too many files are open", L"Hay demasiados archivos abiertos" },
    { L"The device reported an error", L"El dispositivo notificó un error" },
    { L"The network connection was lost", L"Se perdió la conexión de red" },
    { L"The device is not connected", L"El dispositivo no está conectado" },
    { L"The volume is not recognized", L"No se reconoce el volumen" },
    { L"The operation timed out", L"Se agotó el tiempo de espera" },
    { L"The operation is not supported", L"La operación no es compatible" },
    { L"The operation failed", L"La operación falló" },
    { L"The Windows component library was not initialized",
      L"La biblioteca de componentes de Windows no se inicializó" },
    { L"A required component is not registered", L"Un componente necesario no está registrado" },
    { L"The graphics device was lost", L"Se perdió el dispositivo gráfico" },
    { L"Windows error {}", L"Error de Windows {}" },
    { L"Removable Disk", L"Disco extraíble" },
    { L"Network Drive", L"Unidad de red" },
    { L"Disc Drive", L"Unidad de disco" },
    { L"RAM Disk", L"Disco RAM" },
    { L"Local Disk", L"Disco local" },
    { L"A name is required.", L"Se necesita un nombre." },
    { L"\".\" and \"..\" cannot be used as names.",
      L"«.» y «..» no se pueden usar como nombres." },
    { L"The name contains characters that aren't allowed.",
      L"El nombre contiene caracteres no permitidos." },
    { L"That name is reserved by Windows.", L"Windows reserva ese nombre." },
    { L"A name can't end with a dot or a space.",
      L"El nombre no puede terminar en punto ni espacio." },
    { L"The name is too long.", L"El nombre es demasiado largo." },
    { L"The window is not available.", L"La ventana no está disponible." },
    { L"There is not enough memory to enable drag and drop.",
      L"No hay suficiente memoria para activar arrastrar y soltar." },
    { L"The target path is not valid.", L"La ruta de destino no es válida." },
    { L"The folder path is empty.", L"La ruta de la carpeta está vacía." },
    { L"Direct2D could not be initialized.", L"No se pudo inicializar Direct2D." },
    { L"DirectWrite could not be initialized.", L"No se pudo inicializar DirectWrite." },
    { L"Windows Imaging Component could not be initialized.",
      L"No se pudo inicializar el Componente de imágenes de Windows." },
    { L"The typography system could not be initialized.",
      L"No se pudo inicializar el sistema tipográfico." },
    { L"The Direct2D render target could not be created.",
      L"No se pudo crear el destino de representación de Direct2D." },
    { L"The Windows font collection is unavailable.",
      L"La colección de fuentes de Windows no está disponible." },
    { L"No font collection could be loaded.", L"No se pudo cargar ninguna colección de fuentes." },
    { L"The brand image could not be decoded.", L"No se pudo decodificar la imagen de marca." },

    // File type labels.
    { L"Folder", L"Carpeta" },
    { L"File", L"Archivo" },
    { L"PNG image", L"Imagen PNG" },
    { L"JPEG image", L"Imagen JPEG" },
    { L"GIF image", L"Imagen GIF" },
    { L"Bitmap image", L"Imagen de mapa de bits" },
    { L"WebP image", L"Imagen WebP" },
    { L"SVG image", L"Imagen SVG" },
    { L"Icon", L"Icono" },
    { L"TIFF image", L"Imagen TIFF" },
    { L"HEIC image", L"Imagen HEIC" },
    { L"Photoshop document", L"Documento de Photoshop" },
    { L"Illustrator document", L"Documento de Illustrator" },
    { L"RAW image", L"Imagen RAW" },
    { L"Text document", L"Documento de texto" },
    { L"Markdown document", L"Documento Markdown" },
    { L"PDF document", L"Documento PDF" },
    { L"Word document", L"Documento de Word" },
    { L"Excel worksheet", L"Hoja de cálculo de Excel" },
    { L"PowerPoint presentation", L"Presentación de PowerPoint" },
    { L"Rich text document", L"Documento de texto enriquecido" },
    { L"CSV file", L"Archivo CSV" },
    { L"EPUB book", L"Libro EPUB" },
    { L"Log file", L"Archivo de registro" },
    { L"Configuration file", L"Archivo de configuración" },
    { L"JSON file", L"Archivo JSON" },
    { L"XML document", L"Documento XML" },
    { L"YAML file", L"Archivo YAML" },
    { L"HTML document", L"Documento HTML" },
    { L"CSS stylesheet", L"Hoja de estilos CSS" },
    { L"JavaScript file", L"Archivo JavaScript" },
    { L"JavaScript module", L"Módulo JavaScript" },
    { L"TypeScript file", L"Archivo TypeScript" },
    { L"React component", L"Componente de React" },
    { L"Vue component", L"Componente de Vue" },
    { L"C source file", L"Archivo de código C" },
    { L"C header", L"Cabecera de C" },
    { L"C++ source file", L"Archivo de código C++" },
    { L"C++ header", L"Cabecera de C++" },
    { L"C# source file", L"Archivo de código C#" },
    { L"Python file", L"Archivo Python" },
    { L"Rust source file", L"Archivo de código Rust" },
    { L"Go source file", L"Archivo de código Go" },
    { L"Java source file", L"Archivo de código Java" },
    { L"Kotlin source file", L"Archivo de código Kotlin" },
    { L"Swift file", L"Archivo Swift" },
    { L"PHP file", L"Archivo PHP" },
    { L"Ruby file", L"Archivo Ruby" },
    { L"Lua file", L"Archivo Lua" },
    { L"Dart file", L"Archivo Dart" },
    { L"Shell script", L"Script de shell" },
    { L"PowerShell script", L"Script de PowerShell" },
    { L"Windows batch file", L"Archivo por lotes de Windows" },
    { L"SQL file", L"Archivo SQL" },
    { L"ZIP archive", L"Archivo ZIP" },
    { L"7Z archive", L"Archivo 7Z" },
    { L"RAR archive", L"Archivo RAR" },
    { L"TAR archive", L"Archivo TAR" },
    { L"GZIP archive", L"Archivo GZIP" },
    { L"BZIP2 archive", L"Archivo BZIP2" },
    { L"XZ archive", L"Archivo XZ" },
    { L"Disc image", L"Imagen de disco" },
    { L"Cabinet file", L"Archivo CAB" },
    { L"TAR.GZ archive", L"Archivo TAR.GZ" },
    { L"MP3 audio", L"Audio MP3" },
    { L"WAV audio", L"Audio WAV" },
    { L"FLAC audio", L"Audio FLAC" },
    { L"AAC audio", L"Audio AAC" },
    { L"OGG audio", L"Audio OGG" },
    { L"MP4 video", L"Vídeo MP4" },
    { L"MKV video", L"Vídeo MKV" },
    { L"AVI video", L"Vídeo AVI" },
    { L"QuickTime video", L"Vídeo QuickTime" },
    { L"WebM video", L"Vídeo WebM" },
    { L"WMV video", L"Vídeo WMV" },
    { L"Application", L"Aplicación" },
    { L"Windows installer", L"Instalador de Windows" },
    { L"Application extension", L"Extensión de aplicación" },
    { L"System file", L"Archivo del sistema" },
    { L"Shortcut", L"Acceso directo" },
    { L"Database file", L"Archivo de base de datos" },
    { L"SQLite database", L"Base de datos SQLite" },
    { L"Torrent file", L"Archivo torrent" },
    { L"TrueType font", L"Fuente TrueType" },
    { L"OpenType font", L"Fuente OpenType" },
    { L"Web font", L"Fuente web" },
    { L"{} file", L"Archivo {}" },
};

} // namespace

std::wstring_view language_id(Language language) {
    switch (language) {
    case Language::System:
        return L"system";
    case Language::English:
        return L"en";
    case Language::Spanish:
        return L"es";
    }
    return L"system";
}

bool language_from_id(std::wstring_view id, Language& out) {
    if (id == L"system") {
        out = Language::System;
        return true;
    }
    if (id == L"en" || id == L"english") {
        out = Language::English;
        return true;
    }
    if (id == L"es" || id == L"spanish" || id == L"espanol" || id == L"español") {
        out = Language::Spanish;
        return true;
    }
    return false;
}

Language resolve_language(Language language) {
    if (language != Language::System) {
        return language;
    }
    const LANGID ui = GetUserDefaultUILanguage();
    return PRIMARYLANGID(ui) == LANG_SPANISH ? Language::Spanish : Language::English;
}

void set_language(Language language) {
    g_language.store(resolve_language(language), std::memory_order_relaxed);
}

Language language() {
    return g_language.load(std::memory_order_relaxed);
}

std::wstring tr(std::wstring_view english) {
    if (language() == Language::Spanish) {
        const auto found = kSpanish.find(english);
        if (found != kSpanish.end()) {
            return std::wstring(found->second);
        }
    }
    return std::wstring(english);
}

std::wstring tr(std::wstring_view english, std::initializer_list<std::wstring_view> arguments) {
    std::wstring text = tr(english);
    std::size_t position = 0;
    for (const std::wstring_view argument : arguments) {
        const std::size_t placeholder = text.find(L"{}", position);
        if (placeholder == std::wstring::npos) {
            break;
        }
        text.replace(placeholder, 2, argument);
        position = placeholder + argument.size();
    }
    return text;
}

std::wstring count_message(std::size_t count, std::wstring_view singular,
                           std::wstring_view plural) {
    if (count == 1) {
        return tr(singular);
    }
    return tr(plural, { std::to_wstring(count) });
}

} // namespace uf::core
