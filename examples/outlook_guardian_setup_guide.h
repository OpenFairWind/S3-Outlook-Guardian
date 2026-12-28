#ifndef OUTLOOK_GUARDIAN_SETUP_GUIDE_H_
#define OUTLOOK_GUARDIAN_SETUP_GUIDE_H_

// The voice-guided setup of the Outlook Guardian firmware
// (outlook_guardian.cpp): which step the user is at, when to speak it, and
// the sentences in every language.
//
// Like outlook_guardian_logic.h, nothing here depends on Arduino, ESP-IDF or
// SensESP: pio test -e native -f native/test_outlook_guardian_setup_guide

#include <cstdint>
#include <string>
#include <vector>

namespace outlook_guardian {

// In the order the user goes through them.
enum class SetupStep {
  kJoinDevice,       // Join the WiFi network of the device
  kEnterWifi,        // Enter the WiFi details in the web interface
  kRestart,          // Saved: restart the device to use them
  kJoiningWifi,      // Nothing to do: the device is connecting
  kWaitAccessPoint,  // Nothing to do: the device is about to open its network
  kFindServer,       // Looking for the Signal K server
  kApproveAccess,    // Approve the access request on the server
  kDone
};

enum class SetupProblem {
  kNone,
  kWifiPassword,      // The WiFi network refused the password
  kWifiNotFound,      // No such WiFi network in range
  kWifiFailed,        // Any other reason
  kServerNotFound,    // No Signal K server on the network
  kServerUnreachable  // Found, but the connection fails
};

// What the firmware knows about the state of the setup.
struct SetupFacts {
  bool wifi_configured = false;   // The name and password of a network are set
  bool settings_changed = false;  // ... and were changed since the start
  bool wifi_connected = false;    // On the configured network
  bool access_point_active = false;
  bool access_point_joined = false;  // A phone or computer is connected to it
  SetupProblem wifi_problem = SetupProblem::kNone;
  bool server_found = false;
  bool access_pending = false;  // The access request waits for approval
  bool server_connected = false;
};

// Failed attempts to join a WiFi network in a row before it counts as a
// problem: one can fail for no lasting reason.
constexpr uint32_t kWifiFailuresToReport = 3;

// Why the device cannot join the WiFi network, from the reason code of the
// last disconnection (wifi_err_reason_t in ESP-IDF).
inline SetupProblem wifi_problem(uint32_t failures, uint8_t reason) {
  if (failures < kWifiFailuresToReport) {
    return SetupProblem::kNone;
  }
  switch (reason) {
    case 14:   // MIC_FAILURE
    case 15:   // 4WAY_HANDSHAKE_TIMEOUT
    case 202:  // AUTH_FAIL
    case 204:  // HANDSHAKE_TIMEOUT
      return SetupProblem::kWifiPassword;
    case 201:  // NO_AP_FOUND
    case 212:  // NO_AP_FOUND_IN_RSSI_THRESHOLD
      return SetupProblem::kWifiNotFound;
    default:  // Includes a network with an unsupported security mode
      return SetupProblem::kWifiFailed;
  }
}

// Whether the reason code tells of an attempt that failed. The device also
// disconnects on its own between the attempts, which says nothing.
inline bool is_wifi_failure(uint8_t reason) {
  return reason != 8 /* ASSOC_LEAVE */ && reason != 36 /* STA_LEAVING */;
}

inline SetupStep setup_step(const SetupFacts& facts) {
  if (facts.server_connected) {
    return SetupStep::kDone;
  }
  if (facts.wifi_connected) {
    return facts.access_pending ? SetupStep::kApproveAccess
                                : SetupStep::kFindServer;
  }
  if (facts.wifi_configured) {
    if (facts.settings_changed) {
      return SetupStep::kRestart;
    }
    if (facts.wifi_problem == SetupProblem::kNone) {
      return SetupStep::kJoiningWifi;
    }
  }
  if (!facts.access_point_active) {
    return SetupStep::kWaitAccessPoint;
  }
  return facts.access_point_joined ? SetupStep::kEnterWifi
                                   : SetupStep::kJoinDevice;
}

// What to speak.
struct SetupPrompt {
  SetupStep step = SetupStep::kJoinDevice;
  SetupProblem problem = SetupProblem::kNone;
  bool introduction = false;  // Start with what the guide is
};

// Decides when to speak which step. All times are millis() values and may
// wrap.
class SetupGuide {
 public:
  // A step must last this long to be spoken, so that those that are passed
  // quickly are not.
  static constexpr uint32_t kSettleMs = 2000;
  // Longer for what may last a moment only. A phone may leave the network of
  // the device while its user is typing, as the network has no internet; and
  // the connection to the server follows the approval with a delay.
  static constexpr uint32_t kSettleBackMs = 15000;
  // Pause before a step is spoken again, and how many times it is.
  static constexpr uint32_t kRepeatMs = 60000;
  static constexpr int kMaxRepeats = 5;
  // Finding the server and connecting to it takes several attempts.
  static constexpr uint32_t kServerTimeoutMs = 45000;

  // Call periodically. Returns true if `prompt` is to be spoken now.
  bool update(const SetupFacts& facts, uint32_t now, SetupPrompt& prompt) {
    if (finished_) {
      return false;
    }
    const SetupStep step = setup_step(facts);
    if (!observed_ || step != observed_step_) {
      step_since_ms_ = now;
    }
    SetupProblem problem = SetupProblem::kNone;
    if (step == SetupStep::kFindServer) {
      if (now - step_since_ms_ >= kServerTimeoutMs) {
        problem = facts.server_found ? SetupProblem::kServerUnreachable
                                     : SetupProblem::kServerNotFound;
      }
    } else if (step == SetupStep::kJoinDevice ||
               step == SetupStep::kEnterWifi ||
               step == SetupStep::kWaitAccessPoint) {
      problem = facts.wifi_problem;
    }
    if (!observed_ || step != observed_step_ || problem != observed_problem_) {
      observed_ = true;
      observed_step_ = step;
      observed_problem_ = problem;
      observed_since_ms_ = now;
    }

    const bool back = spoken_ && ((spoken_step_ == SetupStep::kEnterWifi &&
                                   step == SetupStep::kJoinDevice) ||
                                  (spoken_step_ == SetupStep::kApproveAccess &&
                                   step == SetupStep::kFindServer));
    if (now - observed_since_ms_ <
        (back ? kSettleBackMs : kSettleMs)) {
      return false;
    }
    const bool changed =
        !spoken_ || step != spoken_step_ || problem != spoken_problem_;
    if (step == SetupStep::kDone) {
      finished_ = true;
      if (!spoken_) {
        return false;  // Was set up all along: nothing to say
      }
    } else if (!changed && !repeat_requested_) {
      if (repeats_ >= kMaxRepeats || now - spoken_at_ms_ < kRepeatMs) {
        return false;
      }
      repeats_++;
    } else {
      repeats_ = 0;
    }

    prompt.step = step;
    // Told already, unless the step is repeated as a whole.
    prompt.problem = changed && spoken_ && problem == spoken_problem_ &&
                             step != SetupStep::kFindServer
                         ? SetupProblem::kNone
                         : problem;
    prompt.introduction = !spoken_ && step == SetupStep::kJoinDevice &&
                          problem == SetupProblem::kNone;
    repeat_requested_ = false;
    spoken_ = true;
    spoken_step_ = step;
    spoken_problem_ = problem;
    spoken_at_ms_ = now;
    return true;
  }

  // Call while the prompt is being spoken: the pause starts at its end.
  void speaking(uint32_t now) { spoken_at_ms_ = now; }

  // Speak the current step again.
  void repeat() { repeat_requested_ = spoken_; }

  // The setup is complete.
  bool finished() const { return finished_; }

 private:
  bool finished_ = false;
  bool repeat_requested_ = false;
  // The step the setup is at
  bool observed_ = false;
  SetupStep observed_step_ = SetupStep::kJoinDevice;
  SetupProblem observed_problem_ = SetupProblem::kNone;
  uint32_t step_since_ms_ = 0;
  uint32_t observed_since_ms_ = 0;
  // The step last spoken
  bool spoken_ = false;
  SetupStep spoken_step_ = SetupStep::kJoinDevice;
  SetupProblem spoken_problem_ = SetupProblem::kNone;
  uint32_t spoken_at_ms_ = 0;
  int repeats_ = 0;
};

///////////////////////////////////////////////////////////////////////////////
// Sentences

// `|` separates the sentences, which are spoken one by one so that an alarm
// can come in between. {ap} stands for the name of the WiFi network of the
// device and {host} for its host name. The names of pages and buttons are in
// English in every language, as they are in the web interface.
struct SetupTexts {
  const char* language;  // Two-letter prefix of the language code
  const char* hyphen;
  const char* introduction;
  const char* join_device;
  // The password of the network of the device. One that the user has chosen
  // is not spoken.
  const char* default_password;
  const char* no_password;
  const char* own_password;
  const char* stay_connected;
  const char* enter_wifi;
  const char* restart;
  const char* joining_wifi;
  const char* wait_access_point;
  const char* find_server;
  const char* approve_access;
  const char* done;
  const char* stopped;
  const char* wifi_password;
  const char* wifi_not_found;
  const char* wifi_failed;
  const char* server_not_found;
  const char* server_unreachable;
};

inline const std::vector<SetupTexts>& setup_texts() {
  static const std::vector<SetupTexts> kTexts = {
      {"en", "hyphen",
       "Welcome. I will guide you through the setup, one step at a time.|"
       "To hear a step again, press the acknowledge button.|"
       "To stop the guide, press the snooze button.",
       "Step 1 of 5. Join my WiFi network.|"
       "On your phone or computer, open the WiFi settings.|"
       "Choose the network named: {ap}.",
       "The password is: this is fine. "
       "Write it as one word, in small letters, without spaces.",
       "It needs no password.",
       "Enter the password that you have chosen for it.",
       "If you are told that there is no internet, stay connected.",
       "Step 2 of 5. Enter the details of your boat's WiFi.|"
       "A setup page may open by itself.|"
       "If it does not, open a web browser, and go to the address: "
       "1 9 2, dot, 1 6 8, dot, 4, dot, 1.|"
       "Open the page named WiFi.|"
       "Switch on the section named Client.|"
       "Choose your network from the list, or type its name.|"
       "Delete what is in the password field, and type the password of your "
       "network. Mind the capital letters.|"
       "Press Save, at the bottom of the page.",
       "Step 3 of 5. Your WiFi details are saved. Now restart me.|"
       "Press the reset button on the board. "
       "Or open the page named System, and press Restart.",
       "I am connecting to your WiFi network. Please wait.",
       "Please wait about one minute. I will open my own network, "
       "so that you can enter the WiFi details.",
       "Step 4 of 5. I am connected to your WiFi network.|"
       "Connect your phone or computer to that network too.|"
       "I am now looking for the Signal K server. "
       "Make sure that it is switched on.",
       "Step 5 of 5. Let me into the Signal K server.|"
       "In a web browser, open the administration page of the server, "
       "and log in.|"
       "Open Security, then Access Requests.|"
       "Select the request from: {host}.|"
       "Set the permissions to Read Write, "
       "and the authentication timeout to Never.|"
       "Press Approve.",
       "Setup complete. I am connected to the Signal K server, "
       "and I will speak your alarms.",
       "Setup guide stopped. It will start again when you restart me.",
       "Your WiFi network did not accept the password.",
       "I cannot find your WiFi network. "
       "It must be in range, and use the 2.4 gigahertz band.",
       "I could not connect to your WiFi network.",
       "I cannot find the Signal K server.|"
       "Check that it is switched on, and on the same WiFi network as me.|"
       "You can also enter its address yourself.|"
       "In a web browser, go to: {host}, dot, local.|"
       "Open the page named Signal K, and switch off Automatic server "
       "discovery.|"
       "Type the address and the port of the server.|"
       "Press Save, then restart me.",
       "I have found the Signal K server, but I cannot connect to it.|"
       "Check that the server is running. I will keep trying."},

      {"it", "trattino",
       "Benvenuto. Ti guiderò nella configurazione, un passo alla volta.|"
       "Per riascoltare un passo, premi il pulsante di conferma.|"
       "Per fermare la guida, premi il pulsante di pausa.",
       "Passo 1 di 5. Collegati alla mia rete WiFi.|"
       "Sul telefono o sul computer, apri le impostazioni WiFi.|"
       "Scegli la rete chiamata: {ap}.",
       "La password è formata da tre parole inglesi, tutte attaccate e in "
       "minuscolo.|"
       "Lettera per lettera: t, h, i, s. i, s. f, i, n, e.",
       "Non serve alcuna password.",
       "Inserisci la password che hai scelto per questa rete.",
       "Se ti viene detto che non c'è internet, resta collegato.",
       "Passo 2 di 5. Inserisci i dati del WiFi della barca.|"
       "Una pagina di configurazione potrebbe aprirsi da sola.|"
       "Altrimenti, apri un browser e vai all'indirizzo: "
       "1 9 2, punto, 1 6 8, punto, 4, punto, 1.|"
       "Apri la pagina WiFi.|"
       "Attiva la sezione Client.|"
       "Scegli la tua rete dalla lista, o scrivi il suo nome.|"
       "Cancella il contenuto del campo password, e scrivi la password della "
       "tua rete. Attenzione alle maiuscole.|"
       "Premi Save, in fondo alla pagina.",
       "Passo 3 di 5. I dati del WiFi sono salvati. Ora riavviami.|"
       "Premi il pulsante di reset sulla scheda. "
       "Oppure apri la pagina System, e premi Restart.",
       "Mi sto collegando alla tua rete WiFi. Attendi.",
       "Attendi circa un minuto. Aprirò la mia rete, "
       "così potrai inserire i dati del WiFi.",
       "Passo 4 di 5. Sono collegato alla tua rete WiFi.|"
       "Collega anche il telefono o il computer a quella rete.|"
       "Ora cerco il server Signal K. Assicurati che sia acceso.",
       "Passo 5 di 5. Autorizzami sul server Signal K.|"
       "In un browser, apri la pagina di amministrazione del server, "
       "ed effettua l'accesso.|"
       "Apri Security, poi Access Requests.|"
       "Seleziona la richiesta di: {host}.|"
       "Imposta i permessi su Read Write, "
       "e la scadenza dell'autenticazione su Never.|"
       "Premi Approve.",
       "Configurazione completata. Sono collegato al server Signal K, "
       "e annuncerò i tuoi allarmi.",
       "Guida fermata. Ripartirà quando mi riavvierai.",
       "La tua rete WiFi non ha accettato la password.",
       "Non trovo la tua rete WiFi. "
       "Deve essere a portata, e usare la banda a 2,4 gigahertz.",
       "Non sono riuscito a collegarmi alla tua rete WiFi.",
       "Non trovo il server Signal K.|"
       "Controlla che sia acceso, e sulla mia stessa rete WiFi.|"
       "Puoi anche inserire tu il suo indirizzo.|"
       "In un browser, vai a: {host}, punto, local.|"
       "Apri la pagina Signal K, e disattiva Automatic server discovery.|"
       "Scrivi l'indirizzo e la porta del server.|"
       "Premi Save, poi riavviami.",
       "Ho trovato il server Signal K, ma non riesco a collegarmi.|"
       "Controlla che il server sia in funzione. Continuerò a provare."},

      {"de", "Bindestrich",
       "Willkommen. Ich führe Sie Schritt für Schritt durch die "
       "Einrichtung.|"
       "Um einen Schritt noch einmal zu hören, drücken Sie die "
       "Bestätigungstaste.|"
       "Um die Anleitung zu beenden, drücken Sie die Schlummertaste.",
       "Schritt 1 von 5. Verbinden Sie sich mit meinem WLAN.|"
       "Öffnen Sie auf dem Telefon oder Computer die WLAN-Einstellungen.|"
       "Wählen Sie das Netzwerk: {ap}.",
       "Das Passwort besteht aus drei englischen Wörtern, "
       "zusammen und klein geschrieben.|"
       "Buchstabe für Buchstabe: t, h, i, s. i, s. f, i, n, e.",
       "Es ist kein Passwort nötig.",
       "Geben Sie das Passwort ein, das Sie dafür gewählt haben.",
       "Falls gemeldet wird, dass es kein Internet gibt, "
       "bleiben Sie verbunden.",
       "Schritt 2 von 5. Geben Sie die Daten Ihres Bord-WLANs ein.|"
       "Vielleicht öffnet sich eine Seite von selbst.|"
       "Wenn nicht, öffnen Sie einen Browser, und gehen Sie zur Adresse: "
       "1 9 2, Punkt, 1 6 8, Punkt, 4, Punkt, 1.|"
       "Öffnen Sie die Seite WiFi.|"
       "Schalten Sie den Bereich Client ein.|"
       "Wählen Sie Ihr Netzwerk aus der Liste, oder geben Sie seinen Namen "
       "ein.|"
       "Löschen Sie den Inhalt des Passwortfelds, und geben Sie das Passwort "
       "Ihres Netzwerks ein. Achten Sie auf Großbuchstaben.|"
       "Drücken Sie Save, unten auf der Seite.",
       "Schritt 3 von 5. Ihre WLAN-Daten sind gespeichert. "
       "Starten Sie mich jetzt neu.|"
       "Drücken Sie die Reset-Taste auf der Platine. "
       "Oder öffnen Sie die Seite System, und drücken Sie Restart.",
       "Ich verbinde mich mit Ihrem WLAN. Bitte warten.",
       "Bitte warten Sie etwa eine Minute. Ich öffne mein eigenes Netzwerk, "
       "damit Sie die WLAN-Daten eingeben können.",
       "Schritt 4 von 5. Ich bin mit Ihrem WLAN verbunden.|"
       "Verbinden Sie auch das Telefon oder den Computer mit diesem "
       "Netzwerk.|"
       "Ich suche jetzt den Signal K Server. "
       "Stellen Sie sicher, dass er eingeschaltet ist.",
       "Schritt 5 von 5. Geben Sie mir Zugang zum Signal K Server.|"
       "Öffnen Sie in einem Browser die Verwaltungsseite des Servers, "
       "und melden Sie sich an.|"
       "Öffnen Sie Security, dann Access Requests.|"
       "Wählen Sie die Anfrage von: {host}.|"
       "Stellen Sie die Berechtigung auf Read Write, "
       "und die Gültigkeit der Anmeldung auf Never.|"
       "Drücken Sie Approve.",
       "Einrichtung abgeschlossen. Ich bin mit dem Signal K Server "
       "verbunden, und werde Ihre Alarme ansagen.",
       "Anleitung beendet. Sie beginnt erneut, wenn Sie mich neu starten.",
       "Ihr WLAN hat das Passwort nicht angenommen.",
       "Ich kann Ihr WLAN nicht finden. "
       "Es muss in Reichweite sein, und das 2,4 Gigahertz Band verwenden.",
       "Ich konnte mich nicht mit Ihrem WLAN verbinden.",
       "Ich kann den Signal K Server nicht finden.|"
       "Prüfen Sie, ob er eingeschaltet ist, und im selben WLAN wie ich.|"
       "Sie können seine Adresse auch selbst eingeben.|"
       "Gehen Sie in einem Browser zu: {host}, Punkt, local.|"
       "Öffnen Sie die Seite Signal K, und schalten Sie Automatic server "
       "discovery aus.|"
       "Geben Sie die Adresse und den Port des Servers ein.|"
       "Drücken Sie Save, und starten Sie mich dann neu.",
       "Ich habe den Signal K Server gefunden, kann mich aber nicht "
       "verbinden.|"
       "Prüfen Sie, ob der Server läuft. Ich versuche es weiter."},

      {"es", "guión",
       "Bienvenido. Le guiaré en la configuración, paso a paso.|"
       "Para volver a oír un paso, pulse el botón de confirmación.|"
       "Para detener la guía, pulse el botón de pausa.",
       "Paso 1 de 5. Conéctese a mi red WiFi.|"
       "En el teléfono o el ordenador, abra los ajustes de WiFi.|"
       "Elija la red llamada: {ap}.",
       "La contraseña son tres palabras inglesas, todas juntas y en "
       "minúsculas.|"
       "Letra por letra: t, h, i, s. i, s. f, i, n, e.",
       "No necesita contraseña.",
       "Introduzca la contraseña que ha elegido para esta red.",
       "Si le avisan de que no hay internet, siga conectado.",
       "Paso 2 de 5. Introduzca los datos del WiFi del barco.|"
       "Puede que se abra una página de configuración.|"
       "Si no, abra un navegador, y vaya a la dirección: "
       "1 9 2, punto, 1 6 8, punto, 4, punto, 1.|"
       "Abra la página WiFi.|"
       "Active la sección Client.|"
       "Elija su red en la lista, o escriba su nombre.|"
       "Borre el contenido del campo de contraseña, y escriba la contraseña "
       "de su red. Atención a las mayúsculas.|"
       "Pulse Save, al final de la página.",
       "Paso 3 de 5. Los datos del WiFi están guardados. Ahora reinícieme.|"
       "Pulse el botón de reset de la placa. "
       "O abra la página System, y pulse Restart.",
       "Me estoy conectando a su red WiFi. Espere, por favor.",
       "Espere un minuto, aproximadamente. Abriré mi propia red, "
       "para que pueda introducir los datos del WiFi.",
       "Paso 4 de 5. Estoy conectado a su red WiFi.|"
       "Conecte también el teléfono o el ordenador a esa red.|"
       "Ahora busco el servidor Signal K. Asegúrese de que está encendido.",
       "Paso 5 de 5. Autoríceme en el servidor Signal K.|"
       "En un navegador, abra la página de administración del servidor, "
       "e inicie sesión.|"
       "Abra Security, y luego Access Requests.|"
       "Seleccione la solicitud de: {host}.|"
       "Ponga los permisos en Read Write, "
       "y la caducidad de la autenticación en Never.|"
       "Pulse Approve.",
       "Configuración terminada. Estoy conectado al servidor Signal K, "
       "y anunciaré sus alarmas.",
       "Guía detenida. Volverá a empezar cuando me reinicie.",
       "Su red WiFi no ha aceptado la contraseña.",
       "No encuentro su red WiFi. "
       "Debe estar al alcance, y usar la banda de 2,4 gigahercios.",
       "No he podido conectarme a su red WiFi.",
       "No encuentro el servidor Signal K.|"
       "Compruebe que está encendido, y en la misma red WiFi que yo.|"
       "También puede introducir su dirección.|"
       "En un navegador, vaya a: {host}, punto, local.|"
       "Abra la página Signal K, y desactive Automatic server discovery.|"
       "Escriba la dirección y el puerto del servidor.|"
       "Pulse Save, y luego reinícieme.",
       "He encontrado el servidor Signal K, pero no puedo conectarme.|"
       "Compruebe que el servidor funciona. Seguiré intentándolo."},

      {"fr", "tiret",
       "Bienvenue. Je vais vous guider dans la configuration, étape par "
       "étape.|"
       "Pour réécouter une étape, appuyez sur le bouton de confirmation.|"
       "Pour arrêter le guide, appuyez sur le bouton de pause.",
       "Étape 1 sur 5. Rejoignez mon réseau WiFi.|"
       "Sur le téléphone ou l'ordinateur, ouvrez les réglages WiFi.|"
       "Choisissez le réseau nommé: {ap}.",
       "Le mot de passe est formé de trois mots anglais, attachés et en "
       "minuscules.|"
       "Lettre par lettre: t, h, i, s. i, s. f, i, n, e.",
       "Il n'y a pas de mot de passe.",
       "Entrez le mot de passe que vous avez choisi pour ce réseau.",
       "Si l'on vous signale qu'il n'y a pas d'internet, restez connecté.",
       "Étape 2 sur 5. Entrez les données du WiFi du bateau.|"
       "Une page de configuration peut s'ouvrir toute seule.|"
       "Sinon, ouvrez un navigateur, et allez à l'adresse: "
       "1 9 2, point, 1 6 8, point, 4, point, 1.|"
       "Ouvrez la page WiFi.|"
       "Activez la section Client.|"
       "Choisissez votre réseau dans la liste, ou écrivez son nom.|"
       "Effacez le contenu du champ du mot de passe, et écrivez le mot de "
       "passe de votre réseau. Attention aux majuscules.|"
       "Appuyez sur Save, en bas de la page.",
       "Étape 3 sur 5. Les données du WiFi sont enregistrées. "
       "Maintenant, redémarrez-moi.|"
       "Appuyez sur le bouton reset de la carte. "
       "Ou ouvrez la page System, et appuyez sur Restart.",
       "Je me connecte à votre réseau WiFi. Veuillez patienter.",
       "Patientez environ une minute. Je vais ouvrir mon propre réseau, "
       "pour que vous puissiez entrer les données du WiFi.",
       "Étape 4 sur 5. Je suis connecté à votre réseau WiFi.|"
       "Connectez aussi le téléphone ou l'ordinateur à ce réseau.|"
       "Je cherche maintenant le serveur Signal K. "
       "Vérifiez qu'il est allumé.",
       "Étape 5 sur 5. Autorisez-moi sur le serveur Signal K.|"
       "Dans un navigateur, ouvrez la page d'administration du serveur, "
       "et identifiez-vous.|"
       "Ouvrez Security, puis Access Requests.|"
       "Sélectionnez la demande de: {host}.|"
       "Réglez les permissions sur Read Write, "
       "et l'expiration de l'authentification sur Never.|"
       "Appuyez sur Approve.",
       "Configuration terminée. Je suis connecté au serveur Signal K, "
       "et j'annoncerai vos alarmes.",
       "Guide arrêté. Il reprendra quand vous me redémarrerez.",
       "Votre réseau WiFi n'a pas accepté le mot de passe.",
       "Je ne trouve pas votre réseau WiFi. "
       "Il doit être à portée, et utiliser la bande de 2,4 gigahertz.",
       "Je n'ai pas pu me connecter à votre réseau WiFi.",
       "Je ne trouve pas le serveur Signal K.|"
       "Vérifiez qu'il est allumé, et sur le même réseau WiFi que moi.|"
       "Vous pouvez aussi entrer son adresse vous-même.|"
       "Dans un navigateur, allez à: {host}, point, local.|"
       "Ouvrez la page Signal K, et désactivez Automatic server discovery.|"
       "Écrivez l'adresse et le port du serveur.|"
       "Appuyez sur Save, puis redémarrez-moi.",
       "J'ai trouvé le serveur Signal K, mais je ne peux pas me connecter.|"
       "Vérifiez que le serveur fonctionne. Je continue d'essayer."},
  };
  return kTexts;
}

// The sentences in the language, e.g. "en-US", or else in English.
inline const SetupTexts& setup_texts_for(const std::string& language) {
  for (const SetupTexts& texts : setup_texts()) {
    if (language.compare(0, 2, texts.language) == 0) {
      return texts;
    }
  }
  return setup_texts().front();
}

// The names and the password spoken in the sentences.
struct SetupNames {
  std::string access_point;
  std::string host;
  enum class Password { kDefault, kNone, kOwn };
  Password password = Password::kDefault;
};

// Say the hyphens of a name, which are lost when it is read out.
inline std::string spoken_name(const std::string& name,
                               const SetupTexts& texts) {
  std::string spoken;
  for (const char c : name) {
    if (c == '-') {
      spoken += std::string(", ") + texts.hyphen + ", ";
    } else {
      spoken += c;
    }
  }
  return spoken;
}

inline std::string replace_all(std::string text, const std::string& from,
                               const std::string& to) {
  for (size_t at = text.find(from); at != std::string::npos;
       at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
  }
  return text;
}

// The sentences of the prompt, in the order to speak them.
inline std::vector<std::string> setup_sentences(const SetupPrompt& prompt,
                                                const SetupTexts& texts,
                                                const SetupNames& names) {
  std::vector<std::string> sentences;
  const auto add = [&](const char* text) {
    const std::string all(text);
    size_t start = 0;
    while (start < all.size()) {
      size_t end = all.find('|', start);
      if (end == std::string::npos) {
        end = all.size();
      }
      // Split before the names are filled in: they may contain anything.
      std::string sentence = all.substr(start, end - start);
      sentence = replace_all(sentence, "{ap}",
                             spoken_name(names.access_point, texts));
      sentence =
          replace_all(sentence, "{host}", spoken_name(names.host, texts));
      sentences.push_back(sentence);
      start = end + 1;
    }
  };

  switch (prompt.problem) {
    case SetupProblem::kServerNotFound:
      add(texts.server_not_found);
      return sentences;
    case SetupProblem::kServerUnreachable:
      add(texts.server_unreachable);
      return sentences;
    case SetupProblem::kWifiPassword:
      add(texts.wifi_password);
      break;
    case SetupProblem::kWifiNotFound:
      add(texts.wifi_not_found);
      break;
    case SetupProblem::kWifiFailed:
      add(texts.wifi_failed);
      break;
    case SetupProblem::kNone:
      break;
  }
  if (prompt.introduction) {
    add(texts.introduction);
  }
  switch (prompt.step) {
    case SetupStep::kJoinDevice:
      add(texts.join_device);
      add(names.password == SetupNames::Password::kDefault
              ? texts.default_password
          : names.password == SetupNames::Password::kNone ? texts.no_password
                                                          : texts.own_password);
      add(texts.stay_connected);
      break;
    case SetupStep::kEnterWifi:
      add(texts.enter_wifi);
      break;
    case SetupStep::kRestart:
      add(texts.restart);
      break;
    case SetupStep::kJoiningWifi:
      add(texts.joining_wifi);
      break;
    case SetupStep::kWaitAccessPoint:
      add(texts.wait_access_point);
      break;
    case SetupStep::kFindServer:
      add(texts.find_server);
      break;
    case SetupStep::kApproveAccess:
      add(texts.approve_access);
      break;
    case SetupStep::kDone:
      add(texts.done);
      break;
  }
  return sentences;
}

}  // namespace outlook_guardian

#endif  // OUTLOOK_GUARDIAN_SETUP_GUIDE_H_
