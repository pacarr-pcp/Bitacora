/**
 * Bitácora de equipo — backend (Google Apps Script)
 *
 * Este script debe vivir DENTRO del Google Sheet (Extensiones > Apps Script),
 * así SpreadsheetApp.getActiveSpreadsheet() apunta directo a esa hoja.
 *
 * Hojas esperadas en el spreadsheet:
 *
 *  Usuarios (primera hoja, cualquiera sea su nombre) → Nombre | Código | Activo | Encargado | Correo
 *    - Activo:    checkbox. Vacío o TRUE = activo. Solo FALSE explícito lo desactiva.
 *    - Encargado: checkbox. Solo las filas en TRUE reciben alertas de "Importante".
 *    - Correo:    email del encargado (solo se usa si Encargado = TRUE).
 *    - UID (columna F, opcional): UID del tag NFC/RFID de la persona. Con formato "Texto sin formato".
 *    - Sigla (columna G, opcional): 3 letras en mayúsculas que muestra la central al pasar el tag.
 *      La central los descarga con ?accion=tags&clave=... (ver más abajo).
 *
 *  "Registros" → ID | Timestamp | Código | Usuario | Etiqueta | Descripción | Motivo | Origen
 *    - Se completa sola, no hace falta tocarla a mano.
 *    - Motivo: solo en la etiqueta Asistencia (marca hecha sin lector).
 *    - Origen: 'web' hoy; 'central' cuando la marca venga del lector con tag.
 */

const HOJA_USUARIOS = 'Usuarios';
const HOJA_REGISTROS = 'Registros';
const ETIQUETA_DEFECTO = 'Aviso';
const ETIQUETAS = ['Aviso', 'Asistencia'];
const ETIQUETA_ASISTENCIA = 'Asistencia'; // solo puede registrarla un usuario con código
// Marcas de asistencia hechas SIN lector (trabajo fuera de la central u olvido de marcar).
// Quedan solo como registro en la bitácora: no entran a la planilla de Asistencia.
const MOTIVOS_ASISTENCIA = ['Trabajo fuera de oficina', 'Olvidé marcar', 'Otro'];
const ORIGEN_WEB = 'web'; // más adelante: 'central' para las marcas con tag
const ETIQUETA_ALERTA = 'Importante'; // pendiente de definir a qué etiqueta engancha el correo
const VENTANA_BORRADO_MS = 60 * 60 * 1000; // 1 hora
const DIAS_HISTORIAL = 30;

function doGet(e) {
  const accion = e && e.parameter && e.parameter.accion;
  if (accion === 'estado') return texto_(estadoParaPlaca_());
  if (accion === 'atender') return texto_(atenderLlamada_(e.parameter.id));
  if (accion === 'tags') return texto_(respuestaTags_(e.parameter.clave));
  return HtmlService.createHtmlOutputFromFile('Index')
    .setTitle('SIMET')
    .addMetaTag('viewport', 'width=device-width, initial-scale=1')
    .setXFrameOptionsMode(HtmlService.XFrameOptionsMode.ALLOWALL);
}

function obtenerEtiquetas() {
  return ETIQUETAS;
}

function obtenerMotivosAsistencia() {
  return MOTIVOS_ASISTENCIA;
}

// Libro "Bitacora". Se usa por ID por si el script no está vinculado al libro.
const ID_LIBRO = '1n95G24oj5YDXh8A2hj_Y-MgQi-D-y_kaCPhjnTCIi_0';

function getLibro_() {
  return SpreadsheetApp.getActiveSpreadsheet() || SpreadsheetApp.openById(ID_LIBRO);
}

function getSheet_(nombre) {
  const libro = getLibro_();
  // Los usuarios están siempre en la primera hoja, sin importar cómo se llame la pestaña.
  if (nombre === HOJA_USUARIOS) return libro.getSheets()[0];
  const hoja = libro.getSheetByName(nombre);
  if (!hoja) throw new Error('No existe la hoja "' + nombre + '". Revisa el nombre exacto de la pestaña.');
  return hoja;
}

function buscarUsuario_(codigo) {
  if (!codigo) return null;
  const datos = getSheet_(HOJA_USUARIOS).getDataRange().getValues();
  for (let i = 1; i < datos.length; i++) {
    const [nombre, cod, activo] = datos[i];
    if (!cod) continue;
    if (String(cod).trim().toLowerCase() === String(codigo).trim().toLowerCase()) {
      if (activo === false) return null;
      return { nombre: String(nombre).trim(), codigo: String(cod).trim() };
    }
  }
  return null;
}

/** Llamada desde el cliente para validar un código antes de habilitar el formulario. */
function validarCodigo(codigo) {
  const usuario = buscarUsuario_(codigo);
  return usuario ? { valido: true, nombre: usuario.nombre } : { valido: false };
}

function obtenerCorreosEncargados_() {
  const datos = getSheet_(HOJA_USUARIOS).getDataRange().getValues();
  const correos = [];
  for (let i = 1; i < datos.length; i++) {
    const [, , , encargado, correo] = datos[i];
    if (encargado === true && correo) correos.push(String(correo).trim());
  }
  return correos;
}

function enviarAlerta_(registro) {
  const correos = obtenerCorreosEncargados_();
  if (correos.length === 0) return;
  const asunto = '⚠️ Bitácora — registro IMPORTANTE';
  const cuerpo = [
    'Se cargó un nuevo registro importante en la bitácora:',
    '',
    'Fecha: ' + registro.timestampTexto,
    'Usuario: ' + registro.usuario,
    'Descripción: ' + registro.descripcion
  ].join('\n');
  MailApp.sendEmail({ to: correos.join(','), subject: asunto, body: cuerpo });
}

/** Pone los títulos de las columnas G y H de "Registros" si todavía no existen. */
function asegurarEncabezados_(hoja) {
  if (!hoja.getRange(1, 7).getValue()) hoja.getRange(1, 7, 1, 2).setValues([['Motivo', 'Origen']]);
}

/** data = { codigo, nombreInvitado, etiqueta, descripcion, motivo (solo Asistencia) } */
function registrarLog(data) {
  const codigo = String(data.codigo || '').trim();
  const nombreInvitado = String(data.nombreInvitado || '').trim();
  const etiqueta = data.etiqueta || ETIQUETA_DEFECTO;
  const descripcion = String(data.descripcion || '').trim();
  const motivo = String(data.motivo || '').trim();

  if (ETIQUETAS.indexOf(etiqueta) === -1) throw new Error('Etiqueta inválida.');
  if (!descripcion) throw new Error('Falta la descripción.');
  if (etiqueta === ETIQUETA_ASISTENCIA && MOTIVOS_ASISTENCIA.indexOf(motivo) === -1) {
    throw new Error('Elige el motivo de la marca de asistencia.');
  }

  let usuario, codigoFinal;
  if (codigo) {
    const encontrado = buscarUsuario_(codigo);
    if (!encontrado) throw new Error('Código no reconocido.');
    usuario = encontrado.nombre;
    codigoFinal = encontrado.codigo;
  } else {
    if (!nombreInvitado) throw new Error('Ingresa tu nombre.');
    if (etiqueta === ETIQUETA_ASISTENCIA) throw new Error('Asistencia solo puede registrarse con código.');
    usuario = nombreInvitado;
    codigoFinal = '';
  }

  const hoja = getSheet_(HOJA_REGISTROS);
  const id = Utilities.getUuid();
  const fecha = new Date();
  asegurarEncabezados_(hoja);
  const motivoFinal = etiqueta === ETIQUETA_ASISTENCIA ? motivo : '';
  hoja.appendRow([id, fecha, codigoFinal, usuario, etiqueta, descripcion, motivoFinal, ORIGEN_WEB]);

  const registro = {
    id: id,
    timestamp: fecha.getTime(),
    timestampTexto: Utilities.formatDate(fecha, Session.getScriptTimeZone(), 'dd/MM/yyyy HH:mm'),
    codigo: codigoFinal,
    usuario: usuario,
    etiqueta: etiqueta,
    descripcion: descripcion,
    motivo: motivoFinal,
    origen: ORIGEN_WEB
  };

  if (etiqueta === ETIQUETA_ALERTA) {
    enviarAlerta_(registro);
  }

  return registro;
}

/** Devuelve los registros de los últimos DIAS_HISTORIAL días, más recientes primero.
 *  Solo usuarios con código válido pueden revisar la bitácora. */
function listarRegistros(codigo, etiquetaFiltro) {
  if (!buscarUsuario_(codigo)) throw new Error('Código no válido. Solo usuarios con código pueden revisar la bitácora.');

  const datos = getSheet_(HOJA_REGISTROS).getDataRange().getValues();
  const limite = new Date();
  limite.setDate(limite.getDate() - DIAS_HISTORIAL);

  const resultado = [];
  for (let i = 1; i < datos.length; i++) {
    const [id, timestamp, codigo, usuario, etiqueta, descripcion, motivo, origen] = datos[i];
    if (!id) continue;
    const fecha = new Date(timestamp);
    if (fecha < limite) continue;
    if (etiquetaFiltro && etiquetaFiltro !== 'Todas' && etiqueta !== etiquetaFiltro) continue;

    resultado.push({
      id: id,
      timestamp: fecha.getTime(),
      timestampTexto: Utilities.formatDate(fecha, Session.getScriptTimeZone(), 'dd/MM/yyyy HH:mm'),
      codigo: codigo,
      usuario: usuario,
      etiqueta: etiqueta,
      descripcion: descripcion,
      motivo: motivo || '',
      origen: origen || ORIGEN_WEB
    });
  }
  resultado.sort((a, b) => b.timestamp - a.timestamp);
  return resultado;
}

function borrarRegistro(id, codigo) {
  if (!codigo) throw new Error('Necesitas tu código para borrar un registro.');
  const hoja = getSheet_(HOJA_REGISTROS);
  const datos = hoja.getDataRange().getValues();

  for (let i = 1; i < datos.length; i++) {
    if (datos[i][0] !== id) continue;

    const [, timestamp, codigoFila] = datos[i];
    if (!codigoFila || String(codigoFila).trim().toLowerCase() !== String(codigo).trim().toLowerCase()) {
      throw new Error('Ese registro no te pertenece.');
    }
    if (Date.now() - new Date(timestamp).getTime() > VENTANA_BORRADO_MS) {
      throw new Error('Ya pasó más de 1 hora desde que se cargó, no se puede descartar.');
    }
    hoja.deleteRow(i + 1);
    return { ok: true };
  }
  throw new Error('Registro no encontrado (puede que ya lo hayan borrado).');
}


// ---------------------------------------------------------------------------
// Llamada desde portería (aviso físico en la oficina)
//
//  - La app (botón "Portería") llama a llamarPorteria().
//  - La placa de la oficina consulta ?accion=estado cada 30 s y responde
//    "SI:<id>" si hay una llamada pendiente o "NO" si no.
//  - Al presionar el pulsador, la placa avisa con ?accion=atender&id=<id>.
// ---------------------------------------------------------------------------

const PROP_LLAMADA = 'llamada';
const EXPIRA_LLAMADA_MS = 5 * 60 * 1000; // sin atender, la llamada caduca a los 5 min

function texto_(t) {
  return ContentService.createTextOutput(t).setMimeType(ContentService.MimeType.TEXT);
}

function leerLlamada_() {
  const raw = PropertiesService.getScriptProperties().getProperty(PROP_LLAMADA);
  return raw ? JSON.parse(raw) : null;
}

function llamadaVigente_(ll) {
  return !!ll && !ll.atendida && (Date.now() - ll.ts) < EXPIRA_LLAMADA_MS;
}

/** Llamada desde el cliente: registra una llamada pendiente (si ya hay una vigente, no crea otra). */
function llamarPorteria() {
  const lock = LockService.getScriptLock();
  lock.waitLock(10000);
  try {
    const actual = leerLlamada_();
    if (llamadaVigente_(actual)) return { id: actual.id, yaActiva: true };
    const nueva = { id: String(Date.now()), ts: Date.now(), atendida: false };
    PropertiesService.getScriptProperties().setProperty(PROP_LLAMADA, JSON.stringify(nueva));
    return { id: nueva.id, yaActiva: false };
  } finally {
    lock.releaseLock();
  }
}

/** Llamada desde el cliente: para mostrarle al guardia si ya atendieron su llamada. */
function estadoLlamada(id) {
  const ll = leerLlamada_();
  if (!ll || ll.id !== id) return { estado: 'desconocida' };
  if (ll.atendida) return { estado: 'atendida' };
  return { estado: llamadaVigente_(ll) ? 'pendiente' : 'expirada' };
}

function estadoParaPlaca_() {
  const ll = leerLlamada_();
  return llamadaVigente_(ll) ? 'SI:' + ll.id : 'NO';
}

function atenderLlamada_(id) {
  const lock = LockService.getScriptLock();
  lock.waitLock(10000);
  try {
    const ll = leerLlamada_();
    if (ll && String(ll.id) === String(id)) {
      ll.atendida = true;
      PropertiesService.getScriptProperties().setProperty(PROP_LLAMADA, JSON.stringify(ll));
    }
    return 'OK';
  } finally {
    lock.releaseLock();
  }
}


// ---------------------------------------------------------------------------
// Lista de tags para la central (lector PN532)
//
//  La central pide ?accion=tags&clave=<CLAVE_PLACA> y recibe texto plano:
//     OK
//     04:A1:B2:C3;PCA
//     ...
//  Una línea por persona activa que tenga UID en la columna F de Usuarios. Lo que va después
//  del ";" es la sigla de la columna G (3 letras en MAYÚSCULAS), que es lo que muestran las
//  matrices LED. Si una persona no tiene sigla, se usa su nombre (sin tildes y en mayúsculas).
//
//  La clave se guarda en el script: Configuración del proyecto > Propiedades de la secuencia
//  de comandos > agregar CLAVE_PLACA. Debe ser la misma que CLAVE_PLACA en firmware/.../secrets.h.
//  Sin esa propiedad, el servicio no entrega nada (la app web es pública y esta lista no debe serlo).
// ---------------------------------------------------------------------------

const PROP_CLAVE_PLACA = 'CLAVE_PLACA';
const COL_UID = 5;   // columna F (índice base 0)
const COL_SIGLA = 6; // columna G

function respuestaTags_(clave) {
  const esperada = PropertiesService.getScriptProperties().getProperty(PROP_CLAVE_PLACA);
  if (!esperada) return 'ERROR: falta la propiedad CLAVE_PLACA en el script';
  if (String(clave || '') !== esperada) return 'ERROR: clave incorrecta';
  return listaTags_();
}

/** Deja el UID como "04:A1:B2:C3" (acepta mayúsculas o minúsculas, con espacios, guiones o sin separador). */
function normalizarUid_(valor) {
  if (valor instanceof Date) return ''; // Sheets lo convirtió en hora: la celda debe ser "Texto sin formato"
  const hex = String(valor).toUpperCase().replace(/[^0-9A-F]/g, '');
  if ([8, 14, 20].indexOf(hex.length) === -1) return ''; // UID de 4, 7 o 10 bytes
  return hex.match(/.{2}/g).join(':');
}

/** Nombre en MAYÚSCULAS, sin tildes ni símbolos (las matrices solo dibujan A-Z, 0-9 y espacio). */
function nombreParaMatriz_(nombre) {
  return String(nombre).normalize('NFD').replace(/[̀-ͯ]/g, '')
    .toUpperCase().replace(/[^A-Z0-9 ]/g, '').replace(/\s+/g, ' ').trim();
}

function listaTags_() {
  const datos = getSheet_(HOJA_USUARIOS).getDataRange().getValues();
  const lineas = ['OK'];
  for (let i = 1; i < datos.length; i++) {
    const fila = datos[i];
    if (fila[2] === false) continue; // Activo desmarcado
    const uid = normalizarUid_(fila[COL_UID]);
    const sigla = nombreParaMatriz_(fila[COL_SIGLA]) || nombreParaMatriz_(fila[0]);
    if (!uid || !sigla) continue;
    lineas.push(uid + ';' + sigla);
  }
  return lineas.join('\n');
}
