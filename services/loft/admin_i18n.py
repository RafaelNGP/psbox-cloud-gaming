"""Dashboard translations and browser language negotiation."""
from contextvars import ContextVar

LANGUAGES = ("en", "es", "fr", "de", "it")
language = ContextVar("dashboard_language", default="pt-BR")
MESSAGES = {
    "Voltar aos relatórios": ["Back to reports", "Volver a informes", "Retour aux rapports", "Zurück zu Berichten", "Torna ai rapporti"],
    "Próxima página": ["Next page", "Página siguiente", "Page suivante", "Nächste Seite", "Pagina successiva"],
    "Página anterior": ["Previous page", "Página anterior", "Page précédente", "Vorherige Seite", "Pagina precedente"],
    "Ver detalhes": ["View details", "Ver detalles", "Voir les détails", "Details anzeigen", "Vedi dettagli"],
    "Relatórios de falha": ["Problem reports", "Informes de fallos", "Rapports d’erreur", "Fehlerberichte", "Segnalazioni di errore"],
    "Resumo dos relatórios indisponível.": ["Report summary unavailable.", "Resumen de informes no disponible.", "Résumé indisponible.", "Berichtszusammenfassung nicht verfügbar.", "Riepilogo non disponibile."],
    "Resumo desatualizado.": ["Summary is out of date.", "Resumen desactualizado.", "Résumé obsolète.", "Zusammenfassung veraltet.", "Riepilogo non aggiornato."],
    "Exibindo os 200 grupos mais recentes.": ["Showing the 200 most recent groups.", "Se muestran los 200 grupos más recientes.", "Affichage des 200 groupes les plus récents.", "Die 200 neuesten Gruppen werden angezeigt.", "Sono visualizzati i 200 gruppi più recenti."],
    "Últimos 30 dias": ["Past 30 days", "Últimos 30 días", "30 derniers jours", "Letzte 30 Tage", "Ultimi 30 giorni"],
    "Nenhum relatório recebido.": ["No reports received.", "No se han recibido informes.", "Aucun rapport reçu.", "Keine Berichte empfangen.", "Nessuna segnalazione ricevuta."],
    "Plataforma": ["Platform", "Plataforma", "Plateforme", "Plattform", "Piattaforma"],
    "Plataformas": ["Platforms", "Plataformas", "Plateformes", "Plattformen", "Piattaforme"],
    "Assinatura": ["Subscription", "Suscripción", "Abonnement", "Abonnement", "Abbonamento"],
    "Transmitindo": ["Streaming", "Transmitiendo", "En streaming", "Streamt", "In streaming"],
    "Transmitindo agora": ["Streaming now", "Transmitiendo ahora", "En streaming maintenant", "Aktuell im Stream", "In streaming ora"],
    "Transmissão": ["Streaming", "Transmisión", "Streaming", "Streaming", "Streaming"],
    "Tempo em transmissão": ["Time streaming", "Tiempo en transmisión", "Temps en streaming", "Streaming-Zeit", "Tempo in streaming"],
    "Não informada": ["Not reported", "Sin informar", "Non renseignée", "Nicht angegeben", "Non indicata"],
    "Todas": ["All", "Todas", "Toutes", "Alle", "Tutte"],
    "%1 online": ["%1 online", "%1 en línea", "%1 en ligne", "%1 online", "%1 online"],
    "%1 ao vivo": ["%1 live", "%1 en vivo", "%1 en direct", "%1 live", "%1 dal vivo"],
    "%1 jogando": ["%1 playing", "%1 jugando", "%1 en jeu", "%1 spielen", "%1 in gioco"],
    "%1 nos minigames": ["%1 in minigames", "%1 en minijuegos", "%1 dans les mini-jeux", "%1 in Minispielen", "%1 nei minigiochi"],
    "Usuários cadastrados": ["Registered users", "Usuarios registrados", "Utilisateurs inscrits", "Registrierte Nutzer", "Utenti registrati"],
    "Plataforma com mais pessoas online agora": ["Top platform online now", "Plataforma con más personas en línea ahora", "Plateforme avec le plus de joueurs en ligne", "Plattform mit den meisten Nutzern online", "Piattaforma con più persone online ora"],
    "Partidas": ["Matches", "Partidas", "Parties", "Partien", "Partite"],
    "Jogando %1": ["Playing %1", "Jugando a %1", "Joue à %1", "Spielt %1", "Gioca a %1"],
    "No Loft": ["In the Loft", "En el Loft", "Dans le Loft", "Im Loft", "Nel Loft"],
    "visto %1": ["seen %1", "visto %1", "vu %1", "gesehen %1", "visto %1"],
    "Sem plataforma": ["No platform", "Sin plataforma", "Sans plateforme", "Ohne Plattform", "Senza piattaforma"],
    "Minigames": ["Minigames", "Minijuegos", "Mini-jeux", "Minispiele", "Minigiochi"],
    "Minigame": ["Minigame", "Minijuego", "Mini-jeu", "Minispiel", "Minigioco"],
    "Tempo médio de partida": ["Avg. match duration", "Tiempo medio por partida", "Durée moyenne de partie", "Ø Spieldauer", "Durata media partita"],
    "Partidas concluídas": ["Completed matches", "Partidas completadas", "Parties terminées", "Abgeschlossene Spiele", "Partite completate"],
    "Vitórias": ["Wins", "Victorias", "Victoires", "Siege", "Vittorie"],
    "Gold/partida": ["Gold/match", "Gold/partida", "Gold/partie", "Gold/Spiel", "Gold/partita"],
    "Gold/hora efetivo": ["Effective Gold/h", "Gold/h efectivo", "Gold/h effectif", "Effektiv Gold/Std.", "Gold/h effettivo"],
    "Concluídas / iniciadas": ["Completed / started", "Completadas / iniciadas", "Terminées / commencées", "Abgeschlossen / gestartet", "Completate / iniziate"],
    "média %1": ["avg %1", "media %1", "moy. %1", "Ø %1", "media %1"],
    "Versão": ["Version", "Versión", "Version", "Version", "Versione"],
    "Tipo": ["Type", "Tipo", "Type", "Typ", "Tipo"],
    "Etapa": ["Stage", "Etapa", "Étape", "Phase", "Fase"],
    "Contexto": ["Context", "Contexto", "Contexte", "Kontext", "Contesto"],
    "Ocorrências": ["Occurrences", "Ocurrencias", "Occurrences", "Vorkommen", "Occorrenze"],
    "Primeiro registro": ["First seen", "Primer registro", "Premier signalement", "Erster Eintrag", "Primo rilevamento"],
    "Último registro": ["Last seen", "Último registro", "Dernier signalement", "Letzter Eintrag", "Ultimo rilevamento"],
    "Contas": [
        "Accounts",
        "Cuentas",
        "Comptes",
        "Konten",
        "Account"
    ],
    "Preços da loja": [
        "Shop prices",
        "Precios de la tienda",
        "Prix de la boutique",
        "Shoppreise",
        "Prezzi del negozio"
    ],
    "Usuários do Loft": [
        "Loft users",
        "Usuarios del Loft",
        "Utilisateurs du Loft",
        "Loft-Nutzer",
        "Utenti del Loft"
    ],
    "Cadastrados": [
        "Registered",
        "Registrados",
        "Inscrits",
        "Registriert",
        "Registrati"
    ],
    "Atividade observada": [
        "Observed activity",
        "Actividad observada",
        "Activité observée",
        "Erfasste Aktivität",
        "Attività osservata"
    ],
    "Presença": [
        "Presence",
        "Presencia",
        "Présence",
        "Anwesenheit",
        "Presenza"
    ],
    "Buscar": [
        "Search",
        "Buscar",
        "Rechercher",
        "Suchen",
        "Cerca"
    ],
    "Buscar item": [
        "Search items",
        "Buscar artículos",
        "Rechercher un article",
        "Artikel suchen",
        "Cerca articoli"
    ],
    "Em exibição": [
        "Visible",
        "Visibles",
        "Visibles",
        "Sichtbar",
        "Visibili"
    ],
    "Ocultos": [
        "Hidden",
        "Ocultos",
        "Masqués",
        "Ausgeblendet",
        "Nascosti"
    ],
    "Visível": [
        "Visible",
        "Visible",
        "Visible",
        "Sichtbar",
        "Visibile"
    ],
    "Oculto": [
        "Hidden",
        "Oculto",
        "Masqué",
        "Ausgeblendet",
        "Nascosto"
    ],
    "Esconder da loja": [
        "Hide from shop",
        "Ocultar de la tienda",
        "Masquer dans la boutique",
        "Im Shop ausblenden",
        "Nascondi dal negozio"
    ],
    "Mostrar na loja": [
        "Show in shop",
        "Mostrar en la tienda",
        "Afficher dans la boutique",
        "Im Shop anzeigen",
        "Mostra nel negozio"
    ],
    "Novo preço": [
        "New price",
        "Nuevo precio",
        "Nouveau prix",
        "Neuer Preis",
        "Nuovo prezzo"
    ],
    "Salvar": [
        "Save",
        "Guardar",
        "Enregistrer",
        "Speichern",
        "Salva"
    ],
    "Restaurar padrão": [
        "Restore default",
        "Restaurar valor inicial",
        "Rétablir le prix par défaut",
        "Standardpreis wiederherstellen",
        "Ripristina prezzo predefinito"
    ],
    "Padrão": [
        "Default",
        "Predeterminado",
        "Par défaut",
        "Standard",
        "Predefinito"
    ],
    "Histórico de alterações": [
        "Change history",
        "Historial de cambios",
        "Historique des modifications",
        "Änderungsverlauf",
        "Cronologia delle modifiche"
    ],
    "Preço atualizado.": [
        "Price updated.",
        "Precio actualizado.",
        "Prix mis à jour.",
        "Preis aktualisiert.",
        "Prezzo aggiornato."
    ],
    "Item escondido da loja.": [
        "Item hidden from the shop.",
        "Artículo ocultado de la tienda.",
        "Article masqué dans la boutique.",
        "Artikel im Shop ausgeblendet.",
        "Articolo nascosto dal negozio."
    ],
    "Item visível na loja.": [
        "Item visible in the shop.",
        "Artículo visible en la tienda.",
        "Article visible dans la boutique.",
        "Artikel im Shop sichtbar.",
        "Articolo visibile nel negozio."
    ],
    "Data (Brasília)": [
        "Date (Brasília)",
        "Fecha (Brasília)",
        "Date (Brasília)",
        "Datum (Brasília)",
        "Data (Brasília)"
    ],
    "Item": [
        "Item",
        "Artículo",
        "Article",
        "Artikel",
        "Articolo"
    ],
    "Anterior": [
        "Previous",
        "Anterior",
        "Précédent",
        "Vorher",
        "Precedente"
    ],
    "Novo": [
        "New",
        "Nuevo",
        "Nouveau",
        "Neu",
        "Nuovo"
    ],
    "Conta": [
        "Account",
        "Cuenta",
        "Compte",
        "Konto",
        "Account"
    ],
    "Atividade": [
        "Activity",
        "Actividad",
        "Activité",
        "Aktivität",
        "Attività"
    ],
    "Tempo online observado": [
        "Observed time online",
        "Tiempo en línea observado",
        "Temps en ligne observé",
        "Erfasste Onlinezeit",
        "Tempo online osservato"
    ],
    "Último sinal UTC": [
        "Last seen (UTC)",
        "Última señal (UTC)",
        "Dernier signal (UTC)",
        "Zuletzt gesehen (UTC)",
        "Ultimo segnale (UTC)"
    ],
    "Origem": [
        "Source",
        "Origen",
        "Source",
        "Quelle",
        "Origine"
    ],
    "Variação": [
        "Change",
        "Variación",
        "Variation",
        "Änderung",
        "Variazione"
    ],
    "Todos": [
        "All",
        "Todos",
        "Tous",
        "Alle",
        "Tutti"
    ],
    "Nenhum registro.": [
        "No records.",
        "Sin registros.",
        "Aucun enregistrement.",
        "Keine Einträge.",
        "Nessun record."
    ],
    "Quantidade": [
        "Quantity",
        "Cantidad",
        "Quantité",
        "Menge",
        "Quantità"
    ],
    "Motivo": [
        "Reason",
        "Motivo",
        "Motif",
        "Grund",
        "Motivo"
    ],
    "Coleção TCG": [
        "TCG collection",
        "Colección TCG",
        "Collection TCG",
        "TCG-Sammlung",
        "Collezione TCG"
    ],
    "Carta": [
        "Card",
        "Carta",
        "Carte",
        "Karte",
        "Carta"
    ],
    "ID e variante": [
        "ID and variant",
        "ID y variante",
        "ID et variante",
        "ID und Variante",
        "ID e variante"
    ],
    "Histórico de Gold": [
        "Gold history",
        "Historial de Gold",
        "Historique du Gold",
        "Gold-Verlauf",
        "Cronologia Gold"
    ],
    "Referência": [
        "Reference",
        "Referencia",
        "Référence",
        "Referenz",
        "Riferimento"
    ],
    "Ajuste": [
        "Adjustment",
        "Ajuste",
        "Ajustement",
        "Anpassung",
        "Rettifica"
    ],
    "Ajuste de suporte": [
        "Support adjustment",
        "Ajuste de soporte",
        "Ajustement du support",
        "Support-Anpassung",
        "Rettifica di supporto"
    ],
    "Aplicar ajuste positivo": [
        "Apply positive adjustment",
        "Aplicar ajuste positivo",
        "Appliquer un ajustement positif",
        "Positive Anpassung anwenden",
        "Applica rettifica positiva"
    ],
    "Crédito": [
        "Credit",
        "Crédito",
        "Crédit",
        "Gutschrift",
        "Credito"
    ],
    "Cartas e variantes distintas": [
        "Distinct cards and variants",
        "Cartas y variantes distintas",
        "Cartes et variantes distinctes",
        "Unterschiedliche Karten und Varianten",
        "Carte e varianti distinte"
    ],
    "Gamertag ou XUID": [
        "Gamertag or XUID",
        "Gamertag o XUID",
        "Gamertag ou XUID",
        "Gamertag oder XUID",
        "Gamertag o XUID"
    ],
    "← Todas as contas": [
        "← All accounts",
        "← Todas las cuentas",
        "← Tous les comptes",
        "← Alle Konten",
        "← Tutti gli account"
    ],
    "Nenhum ajuste manual registrado.": [
        "No manual adjustments recorded.",
        "No hay ajustes manuales registrados.",
        "Aucun ajustement manuel enregistré.",
        "Keine manuellen Anpassungen erfasst.",
        "Nessuna rettifica manuale registrata."
    ],
    "Ajuste registrado.": [
        "Adjustment recorded.",
        "Ajuste registrado.",
        "Ajustement enregistré.",
        "Anpassung erfasst.",
        "Rettifica registrata."
    ],
    "Nenhum item": [
        "No items",
        "Sin artículos",
        "Aucun article",
        "Keine Artikel",
        "Nessun articolo"
    ],
    "Item atualizado.": [
        "Item updated.",
        "Artículo actualizado.",
        "Article mis à jour.",
        "Artikel aktualisiert.",
        "Articolo aggiornato."
    ],
    "Não foi possível salvar. Tente novamente.": [
        "Couldn't save. Try again.",
        "No se pudo guardar. Inténtalo de nuevo.",
        "Impossible d’enregistrer. Réessayez.",
        "Speichern fehlgeschlagen. Versuche es erneut.",
        "Impossibile salvare. Riprova."
    ],
    "Não foi possível atualizar a tela. Confira o catálogo antes de reenviar.": [
        "Couldn't refresh the page. Check the catalog before resubmitting.",
        "No se pudo actualizar la página. Revisa el catálogo antes de reenviar.",
        "Impossible d’actualiser la page. Vérifiez le catalogue avant de renvoyer.",
        "Seite konnte nicht aktualisiert werden. Prüfe den Katalog vor dem erneuten Senden.",
        "Impossibile aggiornare la pagina. Controlla il catalogo prima di inviare di nuovo."
    ],
    "O preço mudou em outra sessão. Atualize o catálogo antes de tentar novamente.": [
        "The price changed in another session. Reload the catalog and try again.",
        "El precio cambió en otra sesión. Recarga el catálogo y vuelve a intentarlo.",
        "Le prix a changé dans une autre session. Rechargez le catalogue et réessayez.",
        "Der Preis wurde in einer anderen Sitzung geändert. Lade den Katalog neu und versuche es erneut.",
        "Il prezzo è cambiato in un’altra sessione. Ricarica il catalogo e riprova."
    ],
    "Acesso administrativo.": [
        "Admin access.",
        "Acceso administrativo.",
        "Accès administrateur.",
        "Admin-Zugriff.",
        "Accesso amministrativo."
    ],
    "Configure a credencial do painel.": [
        "Configure the dashboard credential.",
        "Configura la credencial del panel.",
        "Configurez le mot de passe du tableau de bord.",
        "Richte das Dashboard-Passwort ein.",
        "Configura la credenziale del pannello."
    ],
    "Página ou conta não encontrada.": [
        "Page or account not found.",
        "Página o cuenta no encontrada.",
        "Page ou compte introuvable.",
        "Seite oder Konto nicht gefunden.",
        "Pagina o account non trovato."
    ],
    "Formulário inválido. Abra a loja novamente.": [
        "Invalid form. Reopen the shop.",
        "Formulario no válido. Vuelve a abrir la tienda.",
        "Formulaire invalide. Rouvrez la boutique.",
        "Ungültiges Formular. Öffne den Shop erneut.",
        "Modulo non valido. Riapri il negozio."
    ],
    "Formulário inválido. Abra a conta novamente.": [
        "Invalid form. Reopen the account.",
        "Formulario no válido. Vuelve a abrir la cuenta.",
        "Formulaire invalide. Rouvrez le compte.",
        "Ungültiges Formular. Öffne das Konto erneut.",
        "Modulo non valido. Riapri l’account."
    ],
    "Dados inválidos. Confira o preço.": [
        "Invalid data. Check the price.",
        "Datos no válidos. Revisa el precio.",
        "Données invalides. Vérifiez le prix.",
        "Ungültige Daten. Prüfe den Preis.",
        "Dati non validi. Controlla il prezzo."
    ],
    "Dados inválidos. Confira a quantidade, a carta e o motivo.": [
        "Invalid data. Check the quantity, card and reason.",
        "Datos no válidos. Revisa la cantidad, la carta y el motivo.",
        "Données invalides. Vérifiez la quantité, la carte et le motif.",
        "Ungültige Daten. Prüfe Menge, Karte und Grund.",
        "Dati non validi. Controlla quantità, carta e motivo."
    ],
    "Banco ocupado. Aguarde um instante e reenvie o mesmo formulário.": [
        "Database busy. Wait a moment and resubmit the same form.",
        "Base de datos ocupada. Espera un momento y vuelve a enviar el mismo formulario.",
        "Base de données occupée. Patientez puis renvoyez le même formulaire.",
        "Datenbank ausgelastet. Warte kurz und sende dasselbe Formular erneut.",
        "Database occupato. Attendi un momento e invia di nuovo lo stesso modulo."
    ],
    "Gamertag pendente": [
        "Gamertag pending",
        "Gamertag pendiente",
        "Gamertag en attente",
        "Gamertag ausstehend",
        "Gamertag in attesa"
    ],
    "Próxima página →": [
        "Next page →",
        "Página siguiente →",
        "Page suivante →",
        "Nächste Seite →",
        "Pagina successiva →"
    ],
    "Avatar do Loft": [
        "Loft avatar",
        "Avatar del Loft",
        "Avatar du Loft",
        "Loft-Avatar",
        "Avatar del Loft"
    ],
    "Créditos recentes de 100 Gold ou mais": [
        "Recent credits of 100 Gold or more",
        "Créditos recientes de 100 Gold o más",
        "Crédits récents de 100 Gold ou plus",
        "Kürzliche Gutschriften ab 100 Gold",
        "Crediti recenti di almeno 100 Gold"
    ],
    "Chilling": [
        "Hanging out",
        "En el Loft",
        "Dans le Loft",
        "Im Loft",
        "Nel Loft"
    ],
    "estimado": [
        "estimated",
        "estimado",
        "estimé",
        "geschätzt",
        "stimato"
    ],
    "Tempo online": [
        "Time online",
        "Tiempo en línea",
        "Temps en ligne",
        "Onlinezeit",
        "Tempo online"
    ],
    "Gold passivo diário (renova às 21h de Brasília)": [
        "Daily passive Gold (resets at 21:00 Brasília time)",
        "Gold pasivo diario (reinicio a las 21:00 de Brasilia)",
        "Gold passif quotidien (réinitialisation à 21 h, heure de Brasilia)",
        "Tägliches passives Gold (Reset um 21 Uhr Brasília-Zeit)",
        "Gold passivo giornaliero (azzeramento alle 21:00 di Brasilia)"
    ],
    "Último sinal": [
        "Last seen",
        "Última señal",
        "Dernier signal",
        "Zuletzt gesehen",
        "Ultimo segnale"
    ],
    "A presença do PSBox expira após 60 s. Chilling indica ausência de partida recente (até 10 min). Horários de Brasília.": [
        "PSBox presence expires after 60 seconds. Hanging out means no match in the past 10 minutes. Times are in Brasília time.",
        "La presencia de PSBox caduca tras 60 segundos. En el Loft indica que no hubo partida en los últimos 10 minutos. Hora de Brasilia.",
        "La présence PSBox expire après 60 secondes. Dans le Loft indique qu’aucune partie n’a été jouée depuis 10 minutes. Heure de Brasilia.",
        "Die PSBox-Anwesenheit läuft nach 60 Sekunden ab. Im Loft bedeutet, dass in den letzten 10 Minuten keine Partie gespielt wurde. Uhrzeiten in Brasília-Zeit.",
        "La presenza su PSBox scade dopo 60 secondi. Nel Loft indica che non ci sono state partite negli ultimi 10 minuti. Ora di Brasilia."
    ],
    "Créditos individuais de pelo menos 100 Gold aparecem destacados para revisão.": [
        "Individual credits of at least 100 Gold are highlighted for review.",
        "Los abonos individuales de al menos 100 Gold se resaltan para su revisión.",
        "Les crédits individuels d’au moins 100 Gold sont mis en évidence pour vérification.",
        "Einzelne Gutschriften ab 100 Gold werden zur Prüfung hervorgehoben.",
        "Gli accrediti singoli di almeno 100 Gold sono evidenziati per la verifica."
    ],
    "Preço alterado": [
        "Price changed",
        "Precio modificado",
        "Prix modifié",
        "Preis geändert",
        "Prezzo modificato"
    ],
    "O preço mudou desde que você abriu esta página.": [
        "The price changed since you opened this page.",
        "El precio cambió desde que abriste esta página.",
        "Le prix a changé depuis l’ouverture de cette page.",
        "Der Preis hat sich seit dem Öffnen dieser Seite geändert.",
        "Il prezzo è cambiato da quando hai aperto questa pagina."
    ],
    "Reabra a loja": [
        "Reopen the shop",
        "Vuelve a abrir la tienda",
        "Rouvrez la boutique",
        "Shop erneut öffnen",
        "Riapri il negozio"
    ],
    "Abajur aconchegante com luz quente para o ambiente.": [
        "Cozy lampshade with warm light for the room.",
        "Acogedora pantalla con luz cálida para la habitación.",
        "Abat-jour confortable avec une lumière chaude pour la pièce.",
        "Gemütlicher Lampenschirm mit warmem Licht für den Raum.",
        "Accogliente paralume dalla luce calda per la stanza."
    ],
    "Aberto": [
        "Open",
        "Abierto",
        "Ouvert",
        "Offen",
        "Aperto"
    ],
    "Acabamento liso e uniforme.": [
        "Smooth and uniform finish.",
        "Acabado liso y uniforme.",
        "Finition lisse et uniforme.",
        "Glatte und gleichmäßige Oberfläche.",
        "Finitura liscia ed uniforme."
    ],
    "Acena amigavelmente para os amigos.": [
        "Waves friendly to friends.",
        "Olas amigables con los amigos.",
        "Vagues amicales avec les amis.",
        "Winkt Freunden freundlich zu.",
        "Onde amichevoli verso gli amici."
    ],
    "Acenar": [
        "Wave",
        "Ola",
        "Vague",
        "Welle",
        "Onda"
    ],
    "Alegre": [
        "Joyful",
        "alegre",
        "Joyeux",
        "Fröhlich",
        "Gioioso"
    ],
    "Ardósia Escura": [
        "Dark Slate",
        "Pizarra Oscura",
        "Ardoise Foncé",
        "Dunkler Schiefer",
        "Ardesia scura"
    ],
    "Armação gamer estilosa.": [
        "Stylish gamer frame.",
        "Marco de jugador con estilo.",
        "Cadre gamer élégant.",
        "Stylischer Gamer-Rahmen.",
        "Elegante cornice da gamer."
    ],
    "Assoalho em padrão espinha de peixe.": [
        "Floor in herringbone pattern.",
        "Suelo con diseño de espiga.",
        "Sol à chevrons.",
        "Boden im Fischgrätenmuster.",
        "Pavimento a spina di pesce."
    ],
    "Assobio": [
        "Whistling",
        "Silbando",
        "Sifflet",
        "Pfeifen",
        "Fischio"
    ],
    "Banqueta 1x1 baixa com aro dourado e estofado de veludo na cor que escolher.": [
        "1x1 low stool with golden rim and velvet upholstery in the color of your choice.",
        "Taburete bajo 1x1 con borde dorado y tapizado de terciopelo en el color a elegir.",
        "Tabouret bas 1x1 avec rebord doré et revêtement en velours de la couleur de votre choix.",
        "1x1 niedriger Hocker mit goldenem Rand und Samtpolsterung in der Farbe Ihrer Wahl.",
        "Sgabello basso 1x1 con bordo dorato e rivestimento in velluto nel colore che preferisci."
    ],
    "Banqueta 1x1 baixa estofada em couro capitonê com tachas e aro dourados.": [
        "1x1 low stool upholstered in tufted leather with gold studs and rim.",
        "Taburete bajo 1x1 tapizado en piel capitoné con tachuelas y borde dorados.",
        "Tabouret bas 1x1 recouvert de cuir capitonné avec clous et rebord dorés.",
        "1x1 niedriger Hocker, gepolstert mit getuftetem Leder mit goldenen Nieten und Rand.",
        "1x1 sgabello basso rivestito in pelle capitonnè con borchie e bordo oro."
    ],
    "Banqueta 1x1 de madeira torneada com apoio circular reforçado.": [
        "1x1 turned wood stool with reinforced circular support.",
        "Taburete de madera torneada 1x1 con soporte circular reforzado.",
        "Tabouret 1x1 en bois tourné avec support circulaire renforcé.",
        "1x1 Hocker aus gedrehtem Holz mit verstärkter runder Stütze.",
        "1x1 Sgabello in legno tornito con supporto circolare rinforzato."
    ],
    "Banqueta 1x1 leve de madeira clara com almofada macia personalizável.": [
        "Lightweight 1x1 stool in light wood with customizable soft cushion.",
        "Taburete ligero 1x1 en madera clara con cojín mullido personalizable.",
        "Tabouret léger 1x1 en bois clair avec coussin moelleux personnalisable.",
        "Leichter 1x1-Hocker aus hellem Holz mit anpassbarem weichem Kissen.",
        "Sgabello leggero 1x1 in legno chiaro con morbido cuscino personalizzabile."
    ],
    "Banqueta Cassino Couro": [
        "Leather Casino Stool",
        "Taburete de casino de cuero",
        "Tabouret de casino en cuir",
        "Casino-Hocker aus Leder",
        "Sgabello da casinò in pelle"
    ],
    "Banqueta Clube Veludo": [
        "Velvet Club Stool",
        "Taburete club de terciopelo",
        "Tabouret Club en Velours",
        "Clubhocker aus Samt",
        "Sgabello Club in velluto"
    ],
    "Banqueta Cyber Barra": [
        "Cyber Barra Stool",
        "Taburete Cyber Barra",
        "Tabouret Cyber Barra",
        "Cyber Barra Hocker",
        "Sgabello Cyber Barra"
    ],
    "Banqueta Escandinava": [
        "Scandinavian Stool",
        "Taburete escandinavo",
        "Tabouret Scandinave",
        "Skandinavischer Hocker",
        "Sgabello scandinavo"
    ],
    "Banqueta Madeira Clássica": [
        "Classic Wood Stool",
        "Taburete Clásico de Madera",
        "Tabouret classique en bois",
        "Klassischer Holzhocker",
        "Sgabello classico in legno"
    ],
    "Banqueta Neon Aro": [
        "Neon Rim Stool",
        "Taburete con borde de neón",
        "Tabouret à bord néon",
        "Hocker mit Neonrand",
        "Sgabello con bordo al neon"
    ],
    "Banqueta de Madeira": [
        "Wooden Stool",
        "Taburete de Madera",
        "Tabouret en bois",
        "Holzhocker",
        "Sgabello in legno"
    ],
    "Banqueta gamer 1x1 com apoio circular, material e aro neon personalizáveis.": [
        "1x1 gaming stool with circular support, customizable neon material and rim.",
        "Taburete gaming 1x1 con soporte circular, material neón y borde personalizable.",
        "Tabouret de jeu 1x1 avec support circulaire, matériau néon et rebord personnalisables.",
        "1x1 Gaming-Hocker mit runder Stütze, anpassbarem Neonmaterial und Rand.",
        "Sgabello da gaming 1x1 con supporto circolare, materiale neon e bordo personalizzabili."
    ],
    "Banqueta gamer 1x1 com barra reta, material e faixa neon personalizáveis.": [
        "1x1 gaming stool with straight bar, customizable material and neon strip.",
        "Taburete gaming 1x1 con barra recta, material personalizable y franja neón.",
        "Tabouret gaming 1x1 avec barre droite, matériau personnalisable et bande néon.",
        "1x1 Gaming-Hocker mit gerader Stange, anpassbarem Material und Neonstreifen.",
        "Sgabello da gaming 1x1 con barra dritta, materiale personalizzabile e striscia neon."
    ],
    "Banqueta redonda 1x1 de madeira com almofada personalizável para mesas redondas.": [
        "1x1 round wooden stool with customizable cushion for round tables.",
        "Taburete redondo de madera 1x1 con cojín personalizable para mesas redondas.",
        "Tabouret rond en bois 1x1 avec coussin personnalisable pour tables rondes.",
        "1x1 runder Holzhocker mit anpassbarem Kissen für runde Tische.",
        "Sgabello rotondo in legno 1x1 con cuscino personalizzabile per tavoli rotondi."
    ],
    "Bermuda confortável.": [
        "Comfortable shorts.",
        "Pantalón corto cómodo.",
        "Short confortable.",
        "Bequeme Shorts.",
        "Pantaloncini comodi."
    ],
    "Biquinho": [
        "Pout",
        "Puchero",
        "Moue",
        "Schmollmund",
        "Broncio"
    ],
    "Bolo Festivo": [
        "Festive Cake",
        "Pastel Festivo",
        "Gâteau festif",
        "Festlicher Kuchen",
        "Torta festiva"
    ],
    "Bolo confeitado com 5 fatias para celebrar conquistas.": [
        "Cake made with 5 slices to celebrate achievements.",
        "Pastel elaborado con 5 porciones para celebrar logros.",
        "Gâteau composé de 5 tranches pour célébrer les réalisations.",
        "Kuchen aus 5 Scheiben zur Feier von Erfolgen.",
        "Torta realizzata con 5 fette per festeggiare i traguardi raggiunti."
    ],
    "Bonsai Japonês": [
        "Japanese Bonsai",
        "Bonsái japonés",
        "Bonsaï japonais",
        "Japanischer Bonsai",
        "Bonsai giapponese"
    ],
    "Boné": [
        "Cap",
        "Gorra",
        "Casquette",
        "Kappe",
        "Tappo"
    ],
    "Boné casual estiloso.": [
        "Stylish casual cap.",
        "Gorra informal con estilo.",
        "Casquette décontractée et élégante.",
        "Stylische Freizeitkappe.",
        "Berretto casual ed elegante."
    ],
    "Boquinha lateral descontraída.": [
        "Relaxed side mouth.",
        "Boca lateral relajada.",
        "Bouche latérale décontractée.",
        "Entspannter Seitenmund.",
        "Bocca laterale rilassata."
    ],
    "Botas": [
        "Boots",
        "Botas",
        "Bottes",
        "Stiefel",
        "Stivali"
    ],
    "Botas robustas estilosas.": [
        "Stylish rugged boots.",
        "Botas resistentes y elegantes.",
        "Bottes robustes et élégantes.",
        "Stylische, robuste Stiefel.",
        "Stivali robusti ed eleganti."
    ],
    "Brilhantes": [
        "Shiny",
        "Brillante",
        "Brillant",
        "Glänzend",
        "Lucido"
    ],
    "Cabelo arrepiado estilo anime.": [
        "Anime-style teased hair.",
        "Cabello peinado al estilo anime.",
        "Cheveux taquinés de style anime.",
        "Toupiertes Haar im Anime-Stil.",
        "Capelli cotonati stile anime."
    ],
    "Cabelo comprido solto.": [
        "Long loose hair.",
        "Pelo largo y suelto.",
        "Cheveux longs dénoués.",
        "Langes, lockeres Haar.",
        "Capelli lunghi sciolti."
    ],
    "Cabelo preso atrás.": [
        "Hair tied back.",
        "Cabello recogido hacia atrás.",
        "Cheveux attachés en arrière.",
        "Haare zurückgebunden.",
        "Capelli legati indietro."
    ],
    "Cabine arcade retrô de corrida com iluminação neon rosa.": [
        "Retro racing arcade booth with pink neon lighting.",
        "Cabina arcade de carreras retro con iluminación de neón rosa.",
        "Cabine d'arcade de course rétro avec éclairage au néon rose.",
        "Retro-Renn-Arcade-Kabine mit rosa Neonbeleuchtung.",
        "Cabina arcade da corsa retrò con illuminazione al neon rosa."
    ],
    "Cadeira 1x1 girável em 4 direções com encosto de ripas e almofada personalizável.": [
        "1x1 chair rotatable in 4 directions with slatted back and customizable cushion.",
        "Silla 1x1 giratoria en 4 direcciones con respaldo de lamas y cojín personalizable.",
        "Chaise 1x1 rotative dans 4 directions avec dossier à lattes et coussin personnalisable.",
        "1x1 Stuhl in 4 Richtungen drehbar mit Lattenrost und anpassbarem Kissen.",
        "Sedia 1x1 ruotabile in 4 direzioni con schienale a doghe e cuscino personalizzabile."
    ],
    "Cadeira 1x1 girável em 4 direções com encosto e assento de veludo personalizáveis.": [
        "1x1 chair rotatable in 4 directions with customizable velvet back and seat.",
        "Silla 1x1 giratoria en 4 direcciones con respaldo y asiento de terciopelo personalizable.",
        "Chaise 1x1 rotative dans 4 directions avec dossier et assise en velours personnalisables.",
        "1x1 Stuhl in 4 Richtungen drehbar mit anpassbarer Samtrückenlehne und Sitzfläche.",
        "Sedia 1x1 ruotabile in 4 direzioni con schienale e seduta in velluto personalizzabili."
    ],
    "Cadeira Café c/ Encosto": [
        "Coffee Chair with Back",
        "Silla de café con respaldo",
        "Chaise basse avec dossier",
        "Kaffeestuhl mit Rückenlehne",
        "Poltroncina con schienale"
    ],
    "Cadeira Gamer Pro": [
        "Gamer Pro Chair",
        "Silla Gamer Pro",
        "Chaise Gamer Pro",
        "Gamer Pro Stuhl",
        "Sedia da giocatore professionista"
    ],
    "Cadeira Lounge Veludo": [
        "Velvet Lounge Chair",
        "Sillón de terciopelo",
        "Chaise longue en velours",
        "Samt-Loungesessel",
        "Poltrona lounge in velluto"
    ],
    "Cadeira gamer 1x1 girável com rodinhas, material e faixas neon personalizáveis.": [
        "1x1 swivel gaming chair with wheels, customizable material and neon stripes.",
        "Silla gaming giratoria 1x1 con ruedas, material personalizable y rayas neón.",
        "Chaise de jeu pivotante 1x1 avec roulettes, matériau personnalisable et rayures fluo.",
        "1x1 drehbarer Gaming-Stuhl mit Rollen, anpassbarem Material und Neonstreifen.",
        "Sedia da gaming girevole 1x1 con ruote, materiale personalizzabile e strisce neon."
    ],
    "Caixa de chocolates artesanais com 4 porções.": [
        "Box of artisanal chocolates with 4 portions.",
        "Caja de chocolates artesanales de 4 porciones.",
        "Boîte de chocolats artisanaux de 4 portions.",
        "Schachtel mit handgefertigten Pralinen mit 4 Portionen.",
        "Scatola di cioccolatini artigianali da 4 porzioni."
    ],
    "Calma": [
        "Calm",
        "Serena",
        "Calme",
        "Ruhig",
        "Calma"
    ],
    "Calça cargo urbana.": [
        "Urban cargo pants.",
        "Pantalón cargo urbano.",
        "Pantalon cargo urbain.",
        "Urbane Cargohose.",
        "Pantaloni cargo urbani."
    ],
    "Calça jeans casual.": [
        "Casual jeans.",
        "Vaqueros informales.",
        "Jean décontracté.",
        "Lässige Jeans.",
        "Jeans casual."
    ],
    "Camiseta": [
        "T-Shirt",
        "Camiseta",
        "T-Shirt",
        "T-Shirt",
        "Maglietta"
    ],
    "Camiseta casual vendida por cor.": [
        "Casual t-shirt sold by color.",
        "Camiseta casual vendida por color.",
        "T-shirt décontracté vendu par couleur.",
        "Lässiges T-Shirt, nach Farbe sortiert.",
        "T-shirt casual venduta per colore."
    ],
    "Cano Alto": [
        "High Top",
        "caña alta",
        "Montant",
        "High Top",
        "Piano alto"
    ],
    "Careca": [
        "Bald",
        "Calvo",
        "Chauve",
        "Glatze",
        "Calvo"
    ],
    "Cargo": [
        "Cargo Pants",
        "Pantalones cargo",
        "Pantalon cargo",
        "Cargohose",
        "Pantaloni cargo"
    ],
    "Cesta de Pães": [
        "Bread Basket",
        "Cesta de pan",
        "Corbeille à Pain",
        "Brotkorb",
        "Cestino per il pane"
    ],
    "Cesta de pães frescos com 4 porções.": [
        "Fresh bread basket with 4 servings.",
        "Cesta de pan fresco con 4 raciones.",
        "Corbeille à pain frais avec 4 portions.",
        "Frischbrotkorb mit 4 Portionen.",
        "Cestino di pane fresco con 4 porzioni."
    ],
    "Chanel": [
        "Chanel",
        "Chanel",
        "Chanel",
        "Chanel",
        "Canale"
    ],
    "Chocolates": [
        "Chocolates",
        "Chocolates",
        "Chocolats",
        "Pralinen",
        "Cioccolatini"
    ],
    "Clássico": [
        "Classic",
        "Clásico",
        "Classique",
        "Klassisch",
        "Classico"
    ],
    "Coluna LED RGB com ciclo dinâmico ou cor fixa vibrante. Interaja com [X] para trocar a cor.": [
        "RGB LED speaker with dynamic cycle or vibrant fixed color. Interact with [X] to change the color.",
        "Altavoz LED RGB con ciclo dinámico o color fijo vibrante. Interactúa con [X] para cambiar el color.",
        "Haut-parleur LED RVB avec cycle dynamique ou couleur fixe vibrante. Interagissez avec [X] pour changer la couleur.",
        "RGB-LED-Lautsprecher mit dynamischem Zyklus oder lebendiger fester Farbe. Interagieren Sie mit [X], um die Farbe zu ändern.",
        "Altoparlante LED RGB con ciclo dinamico o colore fisso vibrante. Interagisci con [X] per cambiare il colore."
    ],
    "Confiante": [
        "Confident",
        "Confiado",
        "Confiant",
        "Zuversichtlich",
        "Sicuro"
    ],
    "Console GameCube": [
        "GameCube Console",
        "Consola GameCube",
        "Console GameCube",
        "GameCube-Konsole",
        "Console GameCube"
    ],
    "Console Mega Drive": [
        "Mega Drive Console",
        "Consola Mega Drive",
        "Console Mega Drive",
        "Mega Drive-Konsole",
        "Console Mega Drive"
    ],
    "Console Nintendo 64": [
        "Nintendo 64 Console",
        "Consola Nintendo 64",
        "Console Nintendo 64",
        "Nintendo 64-Konsole",
        "Console Nintendo 64"
    ],
    "Console PS1": [
        "PS1 Console",
        "Consola PS1",
        "Console PS1",
        "PS1-Konsole",
        "Console PS1"
    ],
    "Console PS2": [
        "PS2 Console",
        "Consola PS2",
        "Console PS2",
        "PS2-Konsole",
        "Console PS2"
    ],
    "Console PS3": [
        "PS3 Console",
        "Consola PS3",
        "Console PS3",
        "PS3-Konsole",
        "Console PS3"
    ],
    "Console PS4": [
        "PS4 Console",
        "Consola PS4",
        "Console PS4",
        "PS4-Konsole",
        "Console PS4"
    ],
    "Console PS5": [
        "PS5 Console",
        "Consola PS5",
        "Console PS5",
        "PS5-Konsole",
        "Console PS5"
    ],
    "Console Super Nintendo": [
        "Super Nintendo Console",
        "Consola Super Nintendo",
        "Console Super Nintendo",
        "Super Nintendo-Konsole",
        "Console Super Nintendo"
    ],
    "Console Xbox": [
        "Xbox Console",
        "Consola Xbox",
        "Console Xbox",
        "Xbox-Konsole",
        "Console Xbox"
    ],
    "Console Xbox 360": [
        "Xbox 360 Console",
        "Consola Xbox 360",
        "Console Xbox 360",
        "Xbox 360-Konsole",
        "Console Xbox 360"
    ],
    "Console Xbox One": [
        "Xbox One Console",
        "Consola Xbox One",
        "Console Xbox One",
        "Xbox One-Konsole",
        "Console Xbox One"
    ],
    "Console Xbox Series S": [
        "Xbox Series S Console",
        "Consola Xbox Series S",
        "Console Xbox Series S",
        "Xbox Series S-Konsole",
        "Console Xbox Series S"
    ],
    "Console Xbox Series X": [
        "Xbox Series X Console",
        "Consola Xbox Series X",
        "Console Xbox Series X",
        "Xbox Series X-Konsole",
        "Console Xbox Series X"
    ],
    "Console decorativo para apoiar no rack ou mesa.": [
        "decorativo para apoiar no rack ou mesa. Console",
        "Consola decorativo para apoiar no rack ou mesa.",
        "Console decorativo para apoiar no rack ou mesa.",
        "decorativo para apoiar no rack ou mesa.-Konsole",
        "Console decorativo para apoiar no rack ou mesa."
    ],
    "Console next-gen vertical com leitor de disco para apoiar no rack ou mesa.": [
        "next-gen vertical com leitor de disco para apoiar no rack ou mesa. Console",
        "Consola next-gen vertical com leitor de disco para apoiar no rack ou mesa.",
        "Console next-gen vertical com leitor de disco para apoiar no rack ou mesa.",
        "next-gen vertical com leitor de disco para apoiar no rack ou mesa.-Konsole",
        "Console next-gen vertical com leitor de disco para apoiar no rack ou mesa."
    ],
    "Console retrô compacto para jogar minigames sobre a mesa.": [
        "retrô compacto para jogar minigames sobre a mesa. Console",
        "Consola retrô compacto para jogar minigames sobre a mesa.",
        "Console retrô compacto para jogar minigames sobre a mesa.",
        "retrô compacto para jogar minigames sobre a mesa.-Konsole",
        "Console retrô compacto para jogar minigames sobre a mesa."
    ],
    "Controle DualSense": [
        "DualSense Controller",
        "Mando DualSense",
        "Manette DualSense",
        "DualSense-Controller",
        "Controller DualSense"
    ],
    "Controle DualShock 2": [
        "DualShock 2 Controller",
        "Mando DualShock 2",
        "Manette DualShock 2",
        "DualShock 2-Controller",
        "Controller DualShock 2"
    ],
    "Controle DualShock 3": [
        "DualShock 3 Controller",
        "Mando DualShock 3",
        "Manette DualShock 3",
        "DualShock 3-Controller",
        "Controller DualShock 3"
    ],
    "Controle DualShock 4": [
        "DualShock 4 Controller",
        "Mando DualShock 4",
        "Manette DualShock 4",
        "DualShock 4-Controller",
        "Controller DualShock 4"
    ],
    "Controle GameCube": [
        "GameCube Controller",
        "Mando GameCube",
        "Manette GameCube",
        "GameCube-Controller",
        "Controller GameCube"
    ],
    "Controle Joy-Con": [
        "Joy-Con Controller",
        "Mando Joy-Con",
        "Manette Joy-Con",
        "Joy-Con-Controller",
        "Controller Joy-Con"
    ],
    "Controle Mega Drive": [
        "Mega Drive Controller",
        "Mando Mega Drive",
        "Manette Mega Drive",
        "Mega Drive-Controller",
        "Controller Mega Drive"
    ],
    "Controle Nintendo 64": [
        "Nintendo 64 Controller",
        "Mando Nintendo 64",
        "Manette Nintendo 64",
        "Nintendo 64-Controller",
        "Controller Nintendo 64"
    ],
    "Controle PlayStation": [
        "PlayStation Controller",
        "Mando PlayStation",
        "Manette PlayStation",
        "PlayStation-Controller",
        "Controller PlayStation"
    ],
    "Controle Super Nintendo": [
        "Super Nintendo Controller",
        "Mando Super Nintendo",
        "Manette Super Nintendo",
        "Super Nintendo-Controller",
        "Controller Super Nintendo"
    ],
    "Controle Xbox": [
        "Xbox Controller",
        "Mando Xbox",
        "Manette Xbox",
        "Xbox-Controller",
        "Controller Xbox"
    ],
    "Controle Xbox 360": [
        "Xbox 360 Controller",
        "Mando Xbox 360",
        "Manette Xbox 360",
        "Xbox 360-Controller",
        "Controller Xbox 360"
    ],
    "Controle Xbox One": [
        "Xbox One Controller",
        "Mando Xbox One",
        "Manette Xbox One",
        "Xbox One-Controller",
        "Controller Xbox One"
    ],
    "Controle Xbox Series S": [
        "Xbox Series S Controller",
        "Mando Xbox Series S",
        "Manette Xbox Series S",
        "Xbox Series S-Controller",
        "Controller Xbox Series S"
    ],
    "Controle Xbox Series X": [
        "Xbox Series X Controller",
        "Mando Xbox Series X",
        "Manette Xbox Series X",
        "Xbox Series X-Controller",
        "Controller Xbox Series X"
    ],
    "Controle decorativo para apoiar no rack ou mesa.": [
        "decorativo para apoiar no rack ou mesa. Controller",
        "Mando decorativo para apoiar no rack ou mesa.",
        "Manette decorativo para apoiar no rack ou mesa.",
        "decorativo para apoiar no rack ou mesa.-Controller",
        "Controller decorativo para apoiar no rack ou mesa."
    ],
    "Controle sem fio branco e preto para apoiar no rack ou mesa.": [
        "sem fio branco e preto para apoiar no rack ou mesa. Controller",
        "Mando sem fio branco e preto para apoiar no rack ou mesa.",
        "Manette sem fio branco e preto para apoiar no rack ou mesa.",
        "sem fio branco e preto para apoiar no rack ou mesa.-Controller",
        "Controller sem fio branco e preto para apoiar no rack ou mesa."
    ],
    "Coração": [
        "Heart",
        "Corazón",
        "Coeur",
        "Herz",
        "Cuore"
    ],
    "Corte clássico curto.": [
        "Classic short cut.",
        "Atajo clásico.",
        "Coupe courte classique.",
        "Klassischer Kurzschnitt.",
        "Taglio corto classico."
    ],
    "Corte médio arredondado.": [
        "Medium rounded cut.",
        "Corte medio redondeado.",
        "Coupe arrondie moyenne.",
        "Mittlerer, abgerundeter Schnitt.",
        "Taglio medio arrotondato."
    ],
    "Cortinas": [
        "Curtains",
        "Cortinas",
        "Rideaux",
        "Vorhänge",
        "Tende"
    ],
    "Cortinas laterais de tecido suave.": [
        "Cortinas soft fabric sides.",
        "Cortinas Laterales de tela suave.",
        "Cortinas côtés en tissu doux.",
        "Cortinas weiche Stoffseiten.",
        "Cortinas fianchi in morbido tessuto."
    ],
    "Curto": [
        "Short",
        "Corto",
        "Court",
        "Kurz",
        "Corto"
    ],
    "Cílios Longos": [
        "Long Lashes",
        "pestañas largas",
        "Cils Longs",
        "Lange Wimpern",
        "Ciglia Lunghe"
    ],
    "Dançar": [
        "Dance",
        "Danza",
        "Danse",
        "Tanz",
        "Ballo"
    ],
    "Descalço": [
        "Barefoot",
        "Descalzo",
        "Pieds nus",
        "Barfuß",
        "A piedi nudi"
    ],
    "Determinado": [
        "Determined",
        "Determinado",
        "Déterminé",
        "Ermittelt",
        "Determinato"
    ],
    "Espada-de-São-Jorge": [
        "Snake Plant",
        "Sansevieria",
        "Sansevière",
        "Bogenhanf",
        "Sansevieria"
    ],
    "Espetado": [
        "Spiky",
        "Puntiagudo",
        "Piquant",
        "Stachelig",
        "Appuntito"
    ],
    "Espinha de Peixe": [
        "Herringbone",
        "Espiga",
        "Point de Hongrie",
        "Fischgrät",
        "Spina di pesce"
    ],
    "Estante Retrô": [
        "Retro Bookcase",
        "Librería Retro",
        "Bibliothèque rétro",
        "Retro-Bücherregal",
        "Libreria retrò"
    ],
    "Estante de madeira com livros, discos e colecionáveis.": [
        "Wooden shelf with books, records and collectibles.",
        "Estantería de madera con libros, discos y objetos de colección.",
        "Étagère en bois avec livres, disques et objets de collection.",
        "Holzregal mit Büchern, Schallplatten und Sammlerstücken.",
        "Scaffale in legno con libri, dischi e oggetti da collezione."
    ],
    "Esteiras de tatame trançado.": [
        "Woven tatami mats.",
        "Esteras de tatami tejidas.",
        "Tatami tissés.",
        "Gewebte Tatami-Matten.",
        "Tatami intrecciati."
    ],
    "Estiloso": [
        "Stylish",
        "Elegante",
        "Élégant",
        "Stilvoll",
        "Elegante"
    ],
    "Expressão curiosa em 'o'.": [
        "Curious expression in 'o'.",
        "Curiosa expresión en 'o'.",
        "Curieuse expression en 'o'.",
        "Neugieriger Ausdruck in „o“.",
        "Curiosa espressione in 'o'."
    ],
    "Expressão emburrada e focada.": [
        "Sullen and focused expression.",
        "Expresión hosca y concentrada.",
        "Expression maussade et concentrée.",
        "Mürrischer und konzentrierter Ausdruck.",
        "Espressione imbronciata e concentrata."
    ],
    "Expressão serena padrão.": [
        "Default serene expression.",
        "Expresión serena por defecto.",
        "Expression sereine par défaut.",
        "Standardmäßiger, gelassener Ausdruck.",
        "Espressione serena predefinita."
    ],
    "Fliperama Kart": [
        "Arcade Kart",
        "Kart recreativo",
        "Kart d'Arcade",
        "Arcade-Kart",
        "Kart arcade"
    ],
    "Frigobar Gamer": [
        "Gamer Minibar",
        "Minibar para jugadores",
        "Minibar Gamer",
        "Gamer-Minibar",
        "Minibar per giocatori"
    ],
    "Frigobar Slim": [
        "Slim Minibar",
        "Minibar delgado",
        "Minibar mince",
        "Schlanke Minibar",
        "Minibar sottile"
    ],
    "Frigobar estreito 1x2 com porta de vidro iluminada e espaço no topo para 1 item 1x1.": [
        "Narrow 1x2 minibar with illuminated glass door and space at the top for 1 1x1 item.",
        "Minibar estrecho de 1x2 con puerta de cristal iluminada y espacio en la parte superior para 1 artículo de 1x1.",
        "Minibar étroit 1x2 avec porte vitrée éclairée et espace en haut pour 1 article 1x1.",
        "Schmale 1x2-Minibar mit beleuchteter Glastür und Platz oben für 1 1x1-Artikel.",
        "Minibar stretto 1x2 con porta in vetro illuminata e spazio nella parte superiore per 1 articolo 1x1."
    ],
    "Frigobar iluminado com bebidas geladas e espaço no topo para 1 item 1x1.": [
        "Illuminated minibar with cold drinks and space at the top for 1 item 1x1.",
        "Minibar iluminado con bebidas frías y espacio en la parte superior para 1 artículo 1x1.",
        "Minibar éclairé avec boissons fraîches et espace en haut pour 1 article 1x1.",
        "Beleuchtete Minibar mit Kaltgetränken und Platz oben für 1 Artikel 1x1.",
        "Minibar illuminato con bevande fredde e spazio nella parte superiore per 1 articolo 1x1."
    ],
    "Gatinho": [
        "Kitten",
        "Gatito",
        "Chaton",
        "Kätzchen",
        "Gattino"
    ],
    "Grade Cyber": [
        "Grid Cyber",
        "Cuadrícula Cibernética",
        "Grille Cyber",
        "Grid Cyber",
        "Griglia Cyber"
    ],
    "Headset": [
        "Headset",
        "Auriculares",
        "Casque",
        "Headset",
        "Cuffia"
    ],
    "Headset gamer com LED.": [
        "Gaming headset with LED.",
        "Auriculares para juegos con LED.",
        "Casque de jeu avec LED.",
        "Gaming-Headset mit LED.",
        "Cuffie da gioco con LED."
    ],
    "Janela Chuva Lo-Fi": [
        "Lo-Fi Rain Window",
        "Ventana de lluvia Lo-Fi",
        "Fenêtre anti-pluie Lo-Fi",
        "Lo-Fi-Regenfenster",
        "Finestra antipioggia Lo-Fi"
    ],
    "Janela Skyline": [
        "Skyline Window",
        "Ventana del horizonte",
        "Fenêtre d'horizon",
        "Skyline-Fenster",
        "Finestra Skyline"
    ],
    "Janela aconchegante com chuva suave e brilho violeta. Interaja para abrir ou fechar cortina/persiana.": [
        "Cozy window with soft rain and violet glow. Interact to open or close curtain/blind.",
        "Acogedora ventana con suave lluvia y brillo violeta. Interactúa para abrir o cerrar la cortina/persiana.",
        "Fenêtre confortable avec pluie douce et lueur violette. Interagissez pour ouvrir ou fermer le rideau/store.",
        "Gemütliches Fenster mit sanftem Regen und violettem Schimmer. Interagieren Sie, um Vorhänge/Jalousien zu öffnen oder zu schließen.",
        "Finestra accogliente con pioggia morbida e bagliore viola. Interagisci per aprire o chiudere la tenda/veneziana."
    ],
    "Janela panorâmica com vista noturna da cidade. Interaja para abrir ou fechar cortina/persiana.": [
        "Panoramic window with night view of the city. Interact to open or close curtain/blind.",
        "Ventana panorámica con vista nocturna de la ciudad. Interactúa para abrir o cerrar la cortina/persiana.",
        "Fenêtre panoramique avec vue nocturne sur la ville. Interagissez pour ouvrir ou fermer le rideau/store.",
        "Panoramafenster mit Nachtblick auf die Stadt. Interagieren Sie, um Vorhänge/Jalousien zu öffnen oder zu schließen.",
        "Finestra panoramica con vista notturna sulla città. Interagisci per aprire o chiudere la tenda/veneziana."
    ],
    "Jaqueta": [
        "Jacket",
        "Chaqueta",
        "Veste",
        "Jacke",
        "Giacca"
    ],
    "Jaqueta urbana vendida por cor.": [
        "Urban jacket sold by color.",
        "Chaqueta urbana vendida por color.",
        "Veste urbaine vendue par couleur.",
        "Urban-Jacke, nach Farbe sortiert.",
        "Giacca urbana venduta per colore."
    ],
    "Jeans": [
        "Jeans",
        "Vaqueros",
        "Jean",
        "Jeans",
        "Jeans"
    ],
    "Jogo PSBox TCG": [
        "Game PSBox TCG",
        "Juego PSBox TCG",
        "Jeu PSBox TCG",
        "Spiel PSBox TCG",
        "Gioco PSBox TCG"
    ],
    "Jogo de Poker": [
        "Poker Game",
        "Juego de póquer",
        "Jeu de poker",
        "Pokerspiel",
        "Gioco di poker"
    ],
    "Jogo de UM": [
        "UNO Game",
        "Juego de UNO",
        "Jeu UNO",
        "UNO-Spiel",
        "Gioco UNO"
    ],
    "Kimono": [
        "Kimono",
        "Kimono",
        "Kimono",
        "Kimono",
        "Kimono"
    ],
    "Kimono tradicional vendido por cor.": [
        "Traditional kimono sold by color.",
        "Kimono tradicional vendido por color.",
        "Kimono traditionnel vendu par couleur.",
        "Traditioneller Kimono, nach Farbe sortiert.",
        "Kimono tradizionale venduto per colore."
    ],
    "Kit de Texas Hold'em com fichas para mesas redondas. Gire para Dinâmico ou 1P-4P fixo.": [
        "Texas Hold'em kit with chips for round tables. Rotate to Dynamic or fixed 1P-4P.",
        "Kit Texas Hold'em con fichas para mesas redondas. Gire a Dinámico o fijo 1P-4P.",
        "Kit Texas Hold'em avec jetons pour tables rondes. Passez à 1P-4P dynamique ou fixe.",
        "Texas Hold'em-Set mit Chips für runde Tische. Auf dynamisch oder fest 1P-4P drehen.",
        "Kit Texas Hold'em con fiches per tavoli rotondi. Ruotare su Dinamico o fisso 1P-4P."
    ],
    "Kit de cartas UM para mesas redondas. Gire para escolher modo Dinâmico ou 1P-4P fixo.": [
        "UM card kit for round tables. Rotate to choose Dynamic or fixed 1P-4P mode.",
        "Kit tarjetas UM para mesas redondas. Gire para elegir el modo dinámico o fijo 1P-4P.",
        "Kit de cartes UM pour tables rondes. Tournez pour choisir le mode dynamique ou fixe 1P-4P.",
        "UM-Kartenset für runde Tische. Drehen, um den dynamischen oder festen 1P-4P-Modus auszuwählen.",
        "Kit schede UM per tavoli rotondi. Ruotare per scegliere la modalità Dinamica o fissa 1P-4P."
    ],
    "Letreiro neon decorativo PSBox para a parede do fundo.": [
        "Decorative neon sign PSBox for the back wall.",
        "Letrero de neón decorativo PSBox para la pared del fondo.",
        "Enseigne lumineuse décorative PSBox pour le mur du fond.",
        "Dekoratives Leuchtreklame PSBox für die Rückwand.",
        "Insegna al neon decorativa PSBox per la parete di fondo."
    ],
    "Listras Verticais": [
        "Vertical Stripes",
        "Rayas verticales",
        "Rayures verticales",
        "Vertikale Streifen",
        "Righe verticali"
    ],
    "Longo": [
        "Long",
        "Largo",
        "Longue",
        "Lang",
        "Lungo"
    ],
    "Luminária Neon RGB": [
        "Neon RGB Lamp",
        "Lámpara Neón RGB",
        "Lampe Néon RVB\nLampe Néon",
        "Neon-RGB-Lampe",
        "Lampada al neon RGB"
    ],
    "Luminária Quente": [
        "Warm Lamp",
        "Lámpara cálida",
        "Lampe Chaude",
        "Warme Lampe",
        "Lampada calda"
    ],
    "Luminária Tripé": [
        "Tripod Lamp",
        "Lámpara Trípode",
        "Lampe trépied",
        "Stativlampe",
        "Lampada per treppiede"
    ],
    "Luminária de chão com tripé de madeira e luz quente aconchegante.": [
        "Floor lamp with wooden tripod and cozy warm light.",
        "Lámpara de pie con trípode de madera y una acogedora luz cálida.",
        "Lampadaire avec trépied en bois et lumière chaude et agréable.",
        "Stehleuchte mit Holzstativ und gemütlich warmem Licht.",
        "Lampada da terra con treppiede in legno e luce calda e accogliente."
    ],
    "Luzes decorativas ao redor das janelas.": [
        "Decorative lights around windows.",
        "Luces decorativas alrededor de ventanas.",
        "Lumières décoratives autour des fenêtres.",
        "Dekorative Lichter rund um Fenster.",
        "Luci decorative intorno alle finestre."
    ],
    "Meio sorriso estiloso.": [
        "Stylish half smile.",
        "Media sonrisa con estilo.",
        "Demi-sourire élégant.",
        "Stilvolles halbes Lächeln.",
        "Mezzo sorriso elegante."
    ],
    "Mesa Redonda Cassino": [
        "Casino Round Table",
        "Mesa Redonda de Casino",
        "Table ronde du casino",
        "Casino-Rundtisch",
        "Tavola rotonda del casinò"
    ],
    "Mesa Redonda Neon": [
        "Neon Round Table",
        "Mesa Redonda Neón",
        "Table ronde néon",
        "Neonfarbener runder Tisch",
        "Tavolo rotondo al neon"
    ],
    "Mesa Redonda de Madeira": [
        "Round Wooden Table",
        "Mesa Redonda de Madera",
        "Table ronde en bois",
        "Runder Holztisch",
        "Tavolo rotondo in legno"
    ],
    "Mesa ampla de 5 grids para apoiar comidas, plantas e luminárias.": [
        "Large table with 5 grids to support food, plants and lamps.",
        "Mesa grande con 5 rejillas para apoyar alimentos, plantas y lámparas.",
        "Grande table avec 5 grilles pour supporter nourriture, plantes et lampes.",
        "Großer Tisch mit 5 Gittern zur Ablage von Lebensmitteln, Pflanzen und Lampen.",
        "Tavolo grande con 5 griglie per appoggiare cibo, piante e lampade."
    ],
    "Mesa arcana dedicada ao PSBox TCG com playmat e decks integrados. Interaja para jogar e abrir boosters.": [
        "Arcane table dedicated to PSBox TCG with integrated playmat and decks. Interact to play and open boosters.",
        "Mesa arcana dedicada a PSBox TCG con tapete de juego y decks integrados. Interactúa para jugar y abrir sobres.",
        "Table Arcane dédiée à PSBox TCG avec tapis de jeu et decks intégrés. Interagissez pour jouer et ouvrir des boosters.",
        "Arkaner Tisch für PSBox TCG mit integrierter Spielmatte und Decks. Interagiere, um Booster zu spielen und zu öffnen.",
        "Tavolo arcano dedicato a PSBox TCG con tappetino da gioco e mazzi integrati. Interagisci per giocare e aprire buste."
    ],
    "Mesa de Comidas": [
        "Food Table",
        "Mesa de comida",
        "Table alimentaire",
        "Essenstisch",
        "Tavolo per alimenti"
    ],
    "Mesa de TCG": [
        "TCG Table",
        "TCG Mesa",
        "TCG Tableau",
        "TCG Tabelle",
        "TCG Tavolo"
    ],
    "Mesa redonda 3x2 de madeira maciça estilo loft para decorações 1x1 ou jogos de cartas.": [
        "Loft style solid wood 3x2 round table for 1x1 decorations or card games.",
        "Mesa redonda 3x2 de madera maciza estilo Loft para decoración 1x1 o juegos de cartas.",
        "Table ronde 3x2 en bois massif de style loft pour décorations 1x1 ou jeux de cartes.",
        "Runder 3x2-Tisch aus massivem Holz im Loft-Stil für 1x1-Dekorationen oder Kartenspiele.",
        "Tavolo rotondo 3x2 in legno massello stile loft per decorazioni 1x1 o giochi di carte."
    ],
    "Mesa redonda 3x2 de mogno com aro dourado e feltro personalizável na cor que quiser.": [
        "Round 3x2 mahogany table with golden rim and customizable felt in the color of your choice.",
        "Mesa redonda de caoba 3x2 con borde dorado y fieltro personalizable en el color que elijas.",
        "Table ronde 3x2 en acajou avec cerclage doré et feutre personnalisable dans la couleur de votre choix.",
        "Runder 3x2 Mahagonitisch mit goldenem Rand und anpassbarem Filz in der Farbe Ihrer Wahl.",
        "Tavolo rotondo 3x2 in mogano con bordo dorato e feltro personalizzabile nel colore che preferisci."
    ],
    "Mesa redonda gamer 3x2 com material e aro de luz neon personalizáveis.": [
        "Round gaming table 3x2 with customizable neon light frame and material.",
        "Mesa gaming redonda 3x2 con estructura y material de luz neón personalizable.",
        "Table de jeu ronde 3x2 avec cadre et matériel néon personnalisables.",
        "Runder Gaming-Tisch 3x2 mit anpassbarem Neonlichtrahmen und -material.",
        "Tavolo da gioco rotondo 3x2 con struttura e materiale neon personalizzabile."
    ],
    "Mini Videogame": [
        "Mini Video Game",
        "Mini videojuego",
        "Mini-jeu vidéo",
        "Mini-Videospiel",
        "Mini videogioco"
    ],
    "Miniatura esculpida de bonsai em bandeja cerâmica azul-escura.": [
        "Carved miniature bonsai on a dark blue ceramic tray.",
        "Bonsái en miniatura tallado sobre bandeja de cerámica azul oscuro.",
        "Bonsaï miniature sculpté sur un plateau en céramique bleu foncé.",
        "Geschnitzter Miniatur-Bonsai auf einem dunkelblauen Keramiktablett.",
        "Bonsai in miniatura intagliato su vassoio in ceramica blu scuro."
    ],
    "Moldura limpa sem adornos.": [
        "Clean frame without adornments.",
        "Marco limpio sin adornos.",
        "Cadre épuré sans ornements.",
        "Sauberer Rahmen ohne Verzierungen.",
        "Cornice pulita senza ornamenti."
    ],
    "Moletom": [
        "Sweatshirt",
        "Sudadera",
        "Sweat",
        "Sweatshirt",
        "Felpa"
    ],
    "Moletom grátis em todas as cores.": [
        "Free sweatshirt in all colors.",
        "Sudadera Free en todos los colores.",
        "Sweat-shirt gratuit dans toutes les couleurs.",
        "Kostenloses Sweatshirt in allen Farben.",
        "Felpa in omaggio in tutti i colori."
    ],
    "Mostra um coração flutuante.": [
        "Shows a floating heart.",
        "Muestra un corazón flotante.",
        "Affiche un cœur flottant.",
        "Zeigt ein schwebendes Herz.",
        "Mostra un cuore fluttuante."
    ],
    "Mural de Troféus": [
        "Trophy Wall",
        "Pared de trofeos",
        "Mur de Trophée",
        "Trophäenwand",
        "Trofeo da parete"
    ],
    "Nenhum": [
        "None",
        "Ninguno",
        "Aucun",
        "Keine",
        "Nessuno"
    ],
    "Nintendo Switch no Dock": [
        "Nintendo Switch in Dock",
        "Nintendo Interruptor en el muelle",
        "Nintendo Commutateur dans la station d'accueil",
        "Nintendo Schalter im Dock",
        "Nintendo Passa al dock"
    ],
    "Olhar calmo lo-fi de pálpebras baixas.": [
        "Calm lo-fi low-lidded look.",
        "Aspecto tranquilo de baja fidelidad y párpados bajos.",
        "Look lo-fi calme et à couvercle bas.",
        "Ruhiger Lo-Fi-Look mit niedrigem Deckel.",
        "Look lo-fi calmo con palpebre basse."
    ],
    "Olhar elegante com cílios laterais destacados.": [
        "Elegant look with highlighted side lashes.",
        "Aspecto elegante con pestañas laterales resaltadas.",
        "Look élégant avec cils latéraux mis en valeur.",
        "Eleganter Look mit hervorgehobenen Seitenwimpern.",
        "Look elegante con ciglia laterali in evidenza."
    ],
    "Olhar focado de competidor.": [
        "Focused look of a competitor.",
        "Mirada enfocada de un competidor.",
        "Regard concentré d'un concurrent.",
        "Konzentrierter Look eines Konkurrenten.",
        "Sguardo concentrato di un concorrente."
    ],
    "Olhar semi-cerrado afiado e estiloso.": [
        "Sharp and stylish half-closed look.",
        "Aspecto semicerrado nítido y elegante.",
        "Aspect semi-fermé net et élégant.",
        "Scharfer und stilvoller halbgeschlossener Look.",
        "Look semichiuso deciso ed elegante."
    ],
    "Olhar tranquilo e descontraído.": [
        "Calm and relaxed look.",
        "Mirada tranquila y relajada.",
        "Look calme et détendu.",
        "Ruhiger und entspannter Look.",
        "Sguardo calmo e rilassato."
    ],
    "Olhos expressivos estilo arte conceitual.": [
        "Expressive eyes concept art style.",
        "Estilo artístico conceptual de ojos expresivos.",
        "Style artistique conceptuel aux yeux expressifs.",
        "Ausdrucksstarker Augen-Konzeptkunststil.",
        "Stile concept art occhi espressivi."
    ],
    "Olhos grandes e brilhantes.": [
        "Big, bright eyes.",
        "Ojos grandes y brillantes.",
        "De grands yeux brillants.",
        "Große, leuchtende Augen.",
        "Occhi grandi e luminosi."
    ],
    "Olhos grandes estilo anime com reflexo estelar vivo.": [
        "Big anime-style eyes with vivid star reflection.",
        "Grandes ojos estilo anime con vívidos reflejos de estrellas.",
        "Grands yeux de style anime avec reflets d'étoiles vifs.",
        "Große Augen im Anime-Stil mit lebhaftem Sternreflex.",
        "Grandi occhi in stile anime con vivido riflesso delle stelle."
    ],
    "Olhos sorrindo com bochechas rosadas.": [
        "Smiling eyes with rosy cheeks.",
        "Ojos sonrientes con mejillas sonrosadas.\nTarjetas",
        "Des yeux souriants aux joues roses.\nCartes",
        "Lächelnde Augen mit rosigen Wangen.",
        "Occhi sorridenti con guance rosee."
    ],
    "Pack Bebidas": [
        "Drinks Pack",
        "Paquete de Bebidas",
        "Pack de boissons",
        "Getränkepaket",
        "Confezione Bevande"
    ],
    "Pack Energético Blaze": [
        "Blaze Energy Pack",
        "Paquete de energía Blaze",
        "Pack d'énergie Blaze",
        "Blaze Energiepaket",
        "Pacchetto energetico Blaze"
    ],
    "Pack Energético Neon": [
        "Neon Energy Pack",
        "Paquete de energía de neón",
        "Pack d'énergie néon",
        "Neon-Energiepaket",
        "Pacchetto energia neon"
    ],
    "Pack Energético Prata": [
        "Silver Energy Pack",
        "Paquete de energía plateado",
        "Pack Énergie Argent",
        "Silbernes Energiepaket",
        "Pacchetto energetico argento"
    ],
    "Pack Energético Volt": [
        "Volt Energy Pack",
        "Paquete de energía de voltios",
        "Pack d'énergie Volt",
        "Volt-Energiepaket",
        "Pacchetto energetico Volt"
    ],
    "Pack Refri Cola": [
        "Soda Cola Pack",
        "Paquete de refresco y cola",
        "Paquet de soda-cola",
        "Soda-Cola-Packung",
        "Confezione di soda cola"
    ],
    "Pack Refri Cola Azul": [
        "Blue Cola Soda Pack",
        "Paquete de refresco de cola azul",
        "Paquet de soda au cola bleu",
        "Blaue Cola-Soda-Packung",
        "Confezione di soda cola blu"
    ],
    "Pack Refri Laranja": [
        "Orange Soda Pack",
        "Paquete de refresco de naranja",
        "Paquet de soda à l'orange",
        "Orangen-Soda-Packung",
        "Confezione di aranciata"
    ],
    "Pack Refri Limão": [
        "Lemon Soda Pack",
        "Paquete de refresco de limón",
        "Paquet de soda au citron",
        "Zitronen-Soda-Packung",
        "Confezione di soda al limone"
    ],
    "Pack Suco Laranja": [
        "Orange Juice Pack",
        "Paquete de Jugo de Naranja",
        "Paquet de jus d'orange",
        "Orangensaft-Packung",
        "Confezione di succo d'arancia"
    ],
    "Pack Suco Morango": [
        "Strawberry Juice Pack",
        "Paquete de jugo de fresa",
        "Pack de jus de fraise",
        "Erdbeersaftpaket",
        "Confezione di succo di fragola"
    ],
    "Pack Suco Tropical": [
        "Tropical Juice Pack",
        "Paquete de Jugo Tropical",
        "Pack de jus tropicaux",
        "Tropisches Saftpaket",
        "Confezione di succhi tropicali"
    ],
    "Pack Suco Uva": [
        "Grape Juice Pack",
        "Paquete de jugo de uva",
        "Pack de jus de raisin",
        "Traubensaft-Packung",
        "Confezione di succo d'uva"
    ],
    "Pack com 6 caixinhas de suco de laranja com canudinho.": [
        "Pack of 6 orange juice boxes with straws.",
        "Pack de 6 cajas de zumo de naranja con pajita.",
        "Pack de 6 boites de jus d'orange avec pailles.",
        "Packung mit 6 Orangensaftboxen mit Strohhalmen.",
        "Confezione da 6 scatole di succo d'arancia con cannucce."
    ],
    "Pack com 6 caixinhas de suco de morango com canudinho.": [
        "Pack of 6 strawberry juice boxes with straws.",
        "Pack de 6 cajas de zumo de fresa con pajita.",
        "Pack de 6 boites de jus de fraise avec pailles.",
        "Packung mit 6 Erdbeersaftboxen mit Strohhalmen.",
        "Confezione da 6 scatole di succo di fragola con cannucce."
    ],
    "Pack com 6 caixinhas de suco de uva com canudinho.": [
        "Pack of 6 grape juice boxes with straws.",
        "Pack de 6 cajas de zumo de uva con pajitas.",
        "Pack de 6 boites à jus de raisin avec pailles.",
        "Packung mit 6 Traubensaftboxen mit Strohhalmen.",
        "Confezione da 6 scatole di succo d'uva con cannucce."
    ],
    "Pack com 6 caixinhas de suco tropical com canudinho.": [
        "Pack of 6 tropical juice boxes with straws.",
        "Pack de 6 cajas de zumo tropical con pajitas.",
        "Pack de 6 boîtes de jus tropicaux avec pailles.",
        "Packung mit 6 tropischen Saftboxen mit Strohhalmen.",
        "Confezione da 6 scatole di succhi tropicali con cannucce."
    ],
    "Pack com 6 latas de energético blaze. Cada uso retira 1 lata do pack.": [
        "Pack with 6 cans of blaze energy drink. Each use removes 1 can from the pack.",
        "Pack con 6 latas de bebida energética blaze. Cada uso elimina 1 lata del envase.",
        "Pack de 6 canettes de boisson énergisante Blaze. Chaque utilisation supprime 1 canette du paquet.",
        "Packung mit 6 Dosen Blaze Energy Drink. Bei jeder Verwendung wird 1 Dose aus der Packung entfernt.",
        "Confezione da 6 lattine di bevanda energetica Blaze. Ad ogni utilizzo si toglie 1 lattina dalla confezione."
    ],
    "Pack com 6 latas de energético neon. Cada uso retira 1 lata do pack.": [
        "Pack with 6 cans of neon energy drink. Each use removes 1 can from the pack.",
        "Pack con 6 latas de bebida energética neón. Cada uso elimina 1 lata del envase.",
        "Pack de 6 canettes de boisson énergisante au néon. Chaque utilisation supprime 1 canette du paquet.",
        "Packung mit 6 Dosen Neon-Energy-Drink. Bei jeder Verwendung wird 1 Dose aus der Packung entfernt.",
        "Confezione da 6 lattine di bevanda energetica neon. Ad ogni utilizzo si toglie 1 lattina dalla confezione."
    ],
    "Pack com 6 latas de energético prata. Cada uso retira 1 lata do pack.": [
        "Pack with 6 cans of silver energy drink. Each use removes 1 can from the pack.",
        "Pack con 6 latas de bebida energética plata. Cada uso elimina 1 lata del envase.",
        "Pack de 6 canettes de boisson énergisante argentée. Chaque utilisation supprime 1 canette du paquet.",
        "Packung mit 6 Dosen Silver Energy Drink. Bei jeder Verwendung wird 1 Dose aus der Packung entfernt.",
        "Confezione da 6 lattine di bevanda energetica argento. Ad ogni utilizzo si toglie 1 lattina dalla confezione."
    ],
    "Pack com 6 latas de energético volt. Cada uso retira 1 lata do pack.": [
        "Pack with 6 volt energy drink cans. Each use removes 1 can from the pack.",
        "Pack con latas de bebida energética de 6 voltios. Cada uso elimina 1 lata del envase.",
        "Pack de canettes de boisson énergisante 6 volts. Chaque utilisation supprime 1 canette du paquet.",
        "Pack mit 6-Volt-Energy-Drink-Dosen. Bei jeder Verwendung wird 1 Dose aus der Packung entfernt.",
        "Confezione di lattine per bevande energetiche da 6 volt. Ad ogni utilizzo si toglie 1 lattina dalla confezione."
    ],
    "Pack com 6 latas de refrigerante cola azul. Cada uso retira 1 lata do pack.": [
        "Pack of 6 cans of blue cola. Each use removes 1 can from the pack.",
        "Pack de 6 latas de cola azul. Cada uso elimina 1 lata del envase.",
        "Pack de 6 canettes de cola bleu. Chaque utilisation supprime 1 canette du paquet.",
        "Packung mit 6 Dosen blauer Cola. Bei jeder Verwendung wird 1 Dose aus der Packung entfernt.",
        "Confezione da 6 lattine di cola blu. Ad ogni utilizzo si toglie 1 lattina dalla confezione."
    ],
    "Pack com 6 latas de refrigerante cola gelado. Cada uso retira 1 lata do pack.": [
        "Pack with 6 cans of ice-cold cola. Each use removes 1 can from the pack.",
        "Pack con 6 latas de cola helada. Cada uso elimina 1 lata del envase.",
        "Pack de 6 canettes de cola glacé. Chaque utilisation supprime 1 canette du paquet.",
        "Packung mit 6 Dosen eiskalter Cola. Bei jeder Verwendung wird 1 Dose aus der Packung entfernt.",
        "Confezione da 6 lattine di cola ghiacciata. Ad ogni utilizzo si toglie 1 lattina dalla confezione."
    ],
    "Pack com 6 latas de refrigerante sabor laranja. Cada uso retira 1 lata do pack.": [
        "Pack with 6 cans of orange flavored soft drink. Each use removes 1 can from the pack.",
        "Pack con 6 latas de refresco sabor naranja. Cada uso elimina 1 lata del envase.",
        "Pack de 6 canettes de boisson gazeuse à saveur d'orange. Chaque utilisation supprime 1 canette du paquet.",
        "Packung mit 6 Dosen Erfrischungsgetränk mit Orangengeschmack. Bei jeder Verwendung wird 1 Dose aus der Packung entfernt.",
        "Confezione da 6 lattine di bibita al gusto arancia. Ad ogni utilizzo si toglie 1 lattina dalla confezione."
    ],
    "Pack com 6 latas de refrigerante sabor limão. Cada uso retira 1 lata do pack.": [
        "Pack of 6 cans of lemon-flavored soft drink. Each use removes 1 can from the pack.",
        "Pack de 6 latas de refresco sabor limón. Cada uso elimina 1 lata del envase.",
        "Paquet de 6 canettes de boisson gazeuse au citron. Chaque utilisation supprime 1 canette du paquet.",
        "Packung mit 6 Dosen Erfrischungsgetränk mit Zitronengeschmack. Bei jeder Verwendung wird 1 Dose aus der Packung entfernt.",
        "Confezione da 6 lattine di bibita al gusto di limone. Ad ogni utilizzo si toglie 1 lattina dalla confezione."
    ],
    "Pack de refrigerantes gelados com 5 latas.": [
        "Pack of iced soft drinks with 5 cans.",
        "Pack de refrescos helados con 5 latas.",
        "Pack de boissons gazeuses glacées avec 5 canettes.",
        "Packung mit eisgekühlten Erfrischungsgetränken mit 5 Dosen.",
        "Confezione di bibite ghiacciate con 5 lattine."
    ],
    "Painel acústico de ripas de madeira.": [
        "Wooden slat acoustic panel.",
        "Panel acústico de lamas de madera.",
        "Panneau acoustique à lattes de bois.",
        "Akustikplatte aus Holzlamellen.",
        "Pannello acustico a doghe di legno."
    ],
    "Papel de parede listrado moderno.": [
        "Modern striped wallpaper.",
        "Papel pintado moderno a rayas.",
        "Papier peint à rayures moderne.",
        "Moderne Streifentapete.",
        "Carta da parati moderna a righe."
    ],
    "Parede futurista com grade luminosa.": [
        "Futuristic wall with light grid.",
        "Pared futurista con rejilla luminosa.",
        "Mur futuriste avec grille lumineuse.",
        "Futuristische Wand mit Lichtgitter.",
        "Parete futuristica con griglia luminosa."
    ],
    "Parede rústica de tijolos aparentes.": [
        "Rustic exposed brick wall.",
        "Pared rústica de ladrillo visto.",
        "Mur rustique en briques apparentes.",
        "Rustikale unverputzte Ziegelwand.",
        "Muro rustico in mattoni a vista."
    ],
    "Passinhos animados de comemoração.": [
        "Excited steps of celebration.",
        "Emocionados pasos de celebración.",
        "Étapes excitées de la célébration.",
        "Aufgeregte Schritte zum Feiern.",
        "Concitati passi di festa."
    ],
    "Pedra de ardósia elegante e minimalista.": [
        "Elegant and minimalist slate stone.",
        "Piedra pizarra elegante y minimalista.",
        "Pierre d'ardoise élégante et minimaliste.",
        "Eleganter und minimalistischer Schieferstein.",
        "Pietra ardesia elegante e minimalista."
    ],
    "Persianas": [
        "Blinds",
        "Persianas",
        "Stores",
        "Jalousien",
        "Persiane"
    ],
    "Persianas horizontais ajustáveis.": [
        "Persianas adjustable horizontals.",
        "Persianas horizontales ajustables.",
        "Persianas horizontaux réglables.",
        "Persianas verstellbare Horizontale.",
        "Persianas orizzontali regolabili."
    ],
    "Pintura Lisa": [
        "Plain Painting",
        "Pintura Sencilla",
        "Peinture unie",
        "Schlichtes Gemälde",
        "Verniciatura semplice"
    ],
    "Pisca-Pisca Lo-Fi": [
        "Lo-Fi Flasher",
        "Intermitente de baja fidelidad",
        "Clignotant Lo-Fi",
        "Lo-Fi Flasher",
        "Lampeggiatore Lo-Fi"
    ],
    "Piscadela": [
        "Wink",
        "Guiño",
        "Clin d'œil",
        "Zwinkern",
        "Occhiolino"
    ],
    "Piso clássico de tábuas corridas.": [
        "Classic plank flooring.",
        "Suelo clásico de tarima.",
        "Plancher classique.",
        "Klassischer Dielenboden.",
        "Pavimento classico in listoni."
    ],
    "Piso quadriculado estilo arcade.": [
        "Arcade style checkered floor.",
        "Suelo damero estilo arcade.",
        "Sol à carreaux de style Arcade.",
        "Karierter Boden im Arcade-Stil.",
        "Pavimento a scacchi stile arcade."
    ],
    "Pizza Inteira": [
        "Whole Pizza",
        "Pizza Entera",
        "Pizza entière",
        "Ganze Pizza",
        "Pizza Integrale"
    ],
    "Pizza quentinha com 6 fatias para compartilhar no loft.": [
        "Hot pizza with 6 slices to share in the loft.",
        "Pizza caliente de 6 porciones para compartir en el loft.",
        "Pizza chaude de 6 tranches à partager dans le loft.",
        "Heiße Pizza mit 6 Stücken zum Teilen auf dem Dachboden.",
        "Pizza calda da 6 tranci da condividere in mansarda."
    ],
    "Placa Neon PSBox": [
        "Neon Sign PSBox",
        "Letrero de neón PSBox",
        "Enseigne Néon PSBox",
        "Leuchtreklame PSBox",
        "Insegna al neon PSBox"
    ],
    "Planta Monstera": [
        "Monstera Plant",
        "Planta Monstera",
        "Plante Monstera",
        "Monstera-Pflanze",
        "Pianta Monstera"
    ],
    "Planta Monstera em vaso terracota para o chão ou sobre mesas.": [
        "Monstera plant in a terracotta pot for the floor or on tables.",
        "Planta Monstera en maceta de terracota para suelo o mesa.",
        "Plante Monstera dans un pot en terre cuite pour le sol ou sur les tables.",
        "Monstera-Pflanze im Terrakottatopf für den Boden oder auf Tischen.",
        "Pianta Monstera in vaso di terracotta da terra o da tavolo."
    ],
    "Planta moderna em vaso de cerâmica branca com suporte de madeira.": [
        "Modern plant in a white ceramic pot with wooden support.",
        "Planta moderna en maceta de cerámica blanca con soporte de madera.",
        "Plante moderne dans un pot en céramique blanche avec support en bois.",
        "Moderne Pflanze in einem weißen Keramiktopf mit Holzständer.",
        "Pianta moderna in vaso di ceramica bianca con supporto in legno."
    ],
    "Playmat de duelo TCG para mesas redondas. Gire para Dinâmico/1P/2P em N/S ou L/O.": [
        "Duel playmat TCG for round tables. Rotate to Dynamic/1P/2P in N/S or L/W.",
        "Tapete de duelo TCG para mesas redondas. Gire a Dinámico/1P/2P en N/S o L/W.",
        "Tapis de jeu Duel TCG pour tables rondes. Tournez vers Dynamic/1P/2P en N/S ou L/W.",
        "Duell-Spielmatte TCG für runde Tische. Auf Dynamic/1P/2P in N/S oder L/W drehen.",
        "Tappetino Duello TCG per tavoli rotondi. Ruota su Dinamico/1P/2P in N/S o L/W."
    ],
    "Pose confiante com brilho.": [
        "Confident pose with shine.",
        "Pose segura y brillante.",
        "Pose confiante et brillante.",
        "Selbstbewusste Pose mit Glanz.",
        "Posa sicura e brillante."
    ],
    "Presinha": [
        "Little Fang",
        "Colmillito",
        "Petite canine",
        "Kleiner Fangzahn",
        "Piccola zanna"
    ],
    "Rabo de Cavalo": [
        "Ponytail",
        "Cola de caballo",
        "Queue de cheval",
        "Pferdeschwanz",
        "Coda di cavallo"
    ],
    "Rack da TV": [
        "TV Rack",
        "Estante para TV",
        "Support TV",
        "TV-Rack",
        "Porta TV"
    ],
    "Rack de madeira amplo com 3 apoios superiores para consoles e itens.": [
        "Large wooden rack with 3 upper supports for consoles and items.",
        "Estante grande de madera con 3 soportes superiores para consolas y objetos.",
        "Grand support en bois avec 3 supports supérieurs pour consoles et objets.",
        "Großes Holzregal mit 3 oberen Stützen für Konsolen und Gegenstände.",
        "Rastrelliera grande in legno con 3 supporti superiori per consolle e oggetti."
    ],
    "Regata": [
        "Tank Top",
        "Camiseta sin mangas",
        "Débardeur",
        "Tanktop",
        "Canotta"
    ],
    "Relaxado": [
        "Relaxed",
        "Relajado",
        "Détendu",
        "Entspannt",
        "Rilassato"
    ],
    "Ripado de Madeira": [
        "Wooden Slat",
        "Listón de Madera",
        "Latte en bois",
        "Holzlatte",
        "Doga in legno"
    ],
    "Saia": [
        "Skirt",
        "Falda",
        "Jupe",
        "Rock",
        "Gonna"
    ],
    "Saia estilosa.": [
        "Stylish skirt.",
        "Falda elegante.",
        "Jupe élégante.",
        "Stylischer Rock.",
        "Gonna elegante."
    ],
    "Sem Cortina": [
        "Without Curtain",
        "Sin Cortina",
        "Sans Rideau",
        "Ohne Vorhang",
        "Senza Tenda"
    ],
    "Sem acessório.": [
        "No accessory.",
        "Sin accesorio.",
        "Aucun accessoire.",
        "Kein Zubehör.",
        "Nessun accessorio."
    ],
    "Sem calçado.": [
        "No shoes.",
        "Sin zapatos.",
        "Pas de chaussures.",
        "Keine Schuhe.",
        "Niente scarpe."
    ],
    "Short básico da base.": [
        "Basic foundation shorts.",
        "Shorts básicos de base.",
        "Short de base basique.",
        "Basic-Grundshorts.",
        "Pantaloncini fondotinta basic."
    ],
    "Shorts": [
        "Shorts",
        "Pantalones cortos",
        "Short",
        "Shorts",
        "Pantaloncini"
    ],
    "Sofá Azul-Grafite": [
        "Graphite Blue Sofa",
        "Sofá Azul Grafito",
        "Canapé Bleu Graphite",
        "Graphitblaues Sofa",
        "Divano blu grafite"
    ],
    "Sofá Couro Caramelo": [
        "Caramel Leather Sofa",
        "Sofá de cuero caramelo",
        "Canapé en cuir caramel",
        "Karamellfarbenes Ledersofa",
        "Divano in pelle caramello"
    ],
    "Sofá Creme Linho": [
        "Cream Linen Sofa",
        "Sofá de lino color crema",
        "Canapé en Lin Crème",
        "Sofa aus cremefarbenem Leinen",
        "Divano in lino color crema"
    ],
    "Sofá minimalista de 3 lugares em linho creme com base em madeira. Rotacionável em 4 direções.": [
        "Minimalist 3-seater sofa in cream linen with wooden base. Rotatable in 4 directions.",
        "Sofá minimalista de 3 plazas en lino color crema con base de madera. Giratorio en 4 direcciones.",
        "Canapé 3 places minimaliste en lin crème avec piètement en bois. Rotatif dans 4 directions.",
        "Minimalistisches 3-Sitzer-Sofa aus cremefarbenem Leinen mit Holzgestell. In 4 Richtungen drehbar.",
        "Divano minimalista a 3 posti in lino panna con base in legno. Girevole in 4 direzioni."
    ],
    "Sofá moderno de 3 lugares em tecido azul-grafite. Rotacionável em 4 direções.": [
        "Modern 3-seater sofa in graphite blue fabric. Rotatable in 4 directions.",
        "Moderno sofá de 3 plazas en tela azul grafito. Giratorio en 4 direcciones.",
        "Canapé 3 places moderne en tissu bleu graphite. Rotatif dans 4 directions.",
        "Modernes 3-Sitzer-Sofa aus graphitblauem Stoff. In 4 Richtungen drehbar.",
        "Divano moderno 3 posti in tessuto blu grafite. Girevole in 4 direzioni."
    ],
    "Sofá retrô de 3 lugares em couro caramelo com almofadas. Rotacionável em 4 direções.": [
        "Retro 3-seater sofa in caramel leather with cushions. Rotatable in 4 directions.",
        "Sofá retro de 3 plazas en piel color caramelo con cojines. Giratorio en 4 direcciones.",
        "Canapé rétro 3 places en cuir caramel avec coussins. Rotatif dans 4 directions.",
        "Retro-3-Sitzer-Sofa aus karamellfarbenem Leder mit Kissen. In 4 Richtungen drehbar.",
        "Divano retrò 3 posti in pelle caramello con cuscini. Girevole in 4 direzioni."
    ],
    "Sonolento": [
        "Sleepy",
        "Soñoliento",
        "Somnolent",
        "Schläfrig",
        "Assonnato"
    ],
    "Sorriso": [
        "Smile",
        "Sonrisa",
        "Sourire",
        "Lächeln",
        "Sorridi"
    ],
    "Sorriso ':3' clássico e carismático.": [
        "Classic and charismatic ':3' smile.",
        "Sonrisa ':3' clásica y carismática.",
        "Sourire ':3' classique et charismatique.",
        "Klassisches und charismatisches „:3“-Lächeln.",
        "Sorriso classico e carismatico ':3'."
    ],
    "Sorriso Largo": [
        "Wide Smile",
        "Amplia Sonrisa",
        "Large Sourire",
        "Breites Lächeln",
        "Ampio sorriso"
    ],
    "Sorriso aberto animado.": [
        "Excited open smile.",
        "Sonrisa abierta y emocionada.",
        "Sourire ouvert et excité.",
        "Aufgeregt offenes Lächeln.",
        "Sorriso aperto ed emozionato."
    ],
    "Sorriso leve e amigável.": [
        "Light and friendly smile.",
        "Sonrisa ligera y amable.",
        "Sourire léger et amical.",
        "Helles und freundliches Lächeln.",
        "Sorriso leggero e amichevole."
    ],
    "Sorriso radiante mostrando dentes brancos.": [
        "Radiant smile showing white teeth.",
        "Sonrisa radiante mostrando dientes blancos.",
        "Sourire radieux montrant des dents blanches.",
        "Strahlendes Lächeln mit weißen Zähnen.",
        "Sorriso radioso che mostra denti bianchi."
    ],
    "Sorriso travesso com pequeno canino visível.": [
        "Mischievous smile with small canine visible.",
        "Sonrisa traviesa con pequeño canino visible.",
        "Sourire malicieux avec petite canine visible.",
        "Verschmitztes Lächeln mit sichtbarem kleinem Eckzahn.",
        "Sorriso malizioso con piccolo canino visibile."
    ],
    "Surpreso": [
        "Surprised",
        "Sorprendido",
        "Surpris",
        "Überrascht",
        "Sorpreso"
    ],
    "TV & Console": [
        "TV & Console",
        "TV y consola",
        "Téléviseur et console",
        "Fernseher und Konsole",
        "TV e consolle"
    ],
    "TV 4K Cinema": [
        "TV 4K Cinema",
        "TV Cine 4K",
        "TV 4K Cinéma",
        "TV 4K Kino",
        "TV 4K Cinema"
    ],
    "TV 4K OLED": [
        "4K OLED TV",
        "Televisor OLED 4K",
        "Téléviseur OLED 4K",
        "4K OLED-Fernseher",
        "TV OLED 4K"
    ],
    "TV 4K com moldura chanfrada estilo galeria. Interaja para ligar ou desligar.": [
        "4K TV with gallery style beveled frame. Interact to turn it on or off.",
        "Televisor 4K con marco biselado estilo galería. Interactúa para encenderlo o apagarlo.",
        "Téléviseur 4K avec cadre biseauté de style galerie. Interagissez pour l’activer ou le désactiver.\nTéléviseur 4K",
        "4K-Fernseher mit abgeschrägtem Galerierahmen. Interagieren Sie, um es ein- oder auszuschalten.",
        "TV 4K con cornice smussata in stile galleria. Interagisci per attivarlo o disattivarlo."
    ],
    "TV 4K conectada ao Xbox Cloud Gaming e console PSBox.": [
        "4K TV connected to Xbox Cloud Gaming and PSBox console.",
        "Televisor 4K conectado a Xbox Cloud Gaming y consola PSBox.",
        "connecté au Cloud Gaming Xbox et à la console PSBox.",
        "4K-Fernseher, verbunden mit Xbox Cloud Gaming und PSBox-Konsole.",
        "TV 4K collegata alla console Xbox Cloud Gaming e PSBox."
    ],
    "TV 4K widescreen com soundbar integrada. Interaja para ligar ou desligar.": [
        "4K widescreen TV with integrated soundbar. Interact to turn it on or off.",
        "Televisor de pantalla ancha 4K con barra de sonido integrada. Interactúa para encenderlo o apagarlo.",
        "Téléviseur grand écran 4K avec barre de son intégrée. Interagissez pour l’activer ou le désactiver.",
        "4K-Breitbildfernseher mit integrierter Soundbar. Interagieren Sie, um es ein- oder auszuschalten.",
        "TV widescreen 4K con soundbar integrata. Interagisci per attivarlo o disattivarlo."
    ],
    "TV Galeria Frame": [
        "TV Gallery Frame",
        "Marco de galería de TV",
        "Cadre de galerie TV",
        "TV-Galerierahmen",
        "Cornice per Galleria TV"
    ],
    "TV OLED ultrafina sem bordas na parede do loft. Interaja para ligar ou desligar.": [
        "Ultra-thin borderless OLED TV on loft wall. Interact to turn it on or off.",
        "Televisor OLED ultrafino sin bordes en una pared tipo loft. Interactúa para encenderlo o apagarlo.",
        "Téléviseur OLED ultra fin sans bordure sur mur de loft. Interagissez pour l’activer ou le désactiver.",
        "Ultradünner randloser OLED-Fernseher an der Dachbodenwand. Interagieren Sie, um es ein- oder auszuschalten.",
        "TV OLED ultrasottile senza bordi sulla parete del soppalco. Interagisci per attivarlo o disattivarlo."
    ],
    "Tapete Lounge Azul": [
        "Blue Lounge Rug",
        "Alfombra de salón azul",
        "Tapis de salon bleu",
        "Blauer Lounge-Teppich",
        "Tappeto da salotto blu"
    ],
    "Tapete Neon Luxo": [
        "Luxury Neon Rug",
        "Alfombra Neón de Lujo",
        "Tapis néon de luxe",
        "Luxus-Neon-Teppich",
        "Tappeto neon di lusso"
    ],
    "Tapete amplo (9x5 grids, giratório e sobreponível) com cores personalizáveis.": [
        "Large rug (9x5 grids, rotating and overlapping) with customizable colors.",
        "Alfombra grande (cuadrículas de 9x5, giratorias y superpuestas) con colores personalizables.",
        "Grand tapis (grilles 9x5, tournantes et superposées) aux couleurs personnalisables.",
        "Großer Teppich (9x5 Gitter, rotierend und überlappend) mit anpassbaren Farben.",
        "Tappeto di grandi dimensioni (griglie 9x5, rotanti e sovrapposte) con colori personalizzabili."
    ],
    "Tapete premium (5x4 grids, giratório e sobreponível) com cores personalizáveis.": [
        "Premium rug (5x4 grids, rotating and overlapping) with customizable colors.",
        "Alfombra premium (rejillas 5x4, giratorias y superpuestas) con colores personalizables.",
        "Tapis premium (grilles 5x4, rotatives et superposées) aux couleurs personnalisables.",
        "Premium-Teppich (5x4 Gitter, rotierend und überlappend) mit anpassbaren Farben.",
        "Tappeto Premium (griglie 5x4, rotanti e sovrapposte) con colori personalizzabili."
    ],
    "Tatame Zen": [
        "Tatami Zen",
        "Tatami Zen",
        "Tatami Zen",
        "Tatami Zen",
        "Tatami Zen"
    ],
    "Tijolinho": [
        "Brick",
        "Ladrillo",
        "Brique",
        "Ziegel",
        "Mattone"
    ],
    "Traje Cyber": [
        "Cyber Suit",
        "Traje cibernético",
        "Cyber-combinaison",
        "Cyber-Anzug",
        "Tuta informatica"
    ],
    "Tábuas de Madeira": [
        "Wooden Planks",
        "Tablones de madera",
        "Planches de bois",
        "Holzbretter",
        "Assi in legno"
    ],
    "Tênis": [
        "Sneakers",
        "Zapatillas",
        "Baskets",
        "Turnschuhe",
        "Scarpe da ginnastica"
    ],
    "Tênis esportivo casual.": [
        "Casual sports sneakers.",
        "Zapatillas deportivas casual.",
        "Baskets de sport décontractées.",
        "Lässige Sport-Sneaker.",
        "Scarpe da ginnastica sportive casual."
    ],
    "Tênis retrô de cano alto.": [
        "Retro high-top sneakers.",
        "Zapatillas altas retro.",
        "Baskets montantes rétro.",
        "Retro-High-Top-Sneaker.",
        "Sneaker alte dal gusto retrò."
    ],
    "Um olho aberto expressivo e outro piscando alegremente.": [
        "One eye open expressively and the other blinking happily.",
        "Un ojo abierto expresivamente y el otro parpadeando alegremente.",
        "Un œil ouvert de manière expressive et l'autre clignant joyeusement.",
        "Ein Auge öffnet sich ausdrucksstark und das andere blinzelt fröhlich.",
        "Un occhio è aperto espressamente e l'altro sbatte le palpebre felicemente."
    ],
    "Uniforme futurista vendido por cor.": [
        "Futuristic uniform sold by color.",
        "Uniforme futurista vendido por color.",
        "Uniforme futuriste vendu par couleur.",
        "Futuristische Uniform, nach Farbe sortiert.",
        "Uniforme futuristica venduta per colore."
    ],
    "Vestido": [
        "Dress",
        "Vestido",
        "Robe",
        "Kleid",
        "Abito"
    ],
    "Vestido casual vendido por cor.": [
        "Casual dress sold by color.",
        "Vestido casual vendido por color.",
        "Robe décontractée vendue par couleur.",
        "Freizeitkleid, nach Farbe sortiert.",
        "Abito casual venduto per colore."
    ],
    "Visual básico sem sobreposição.": [
        "Basic look without overlay.",
        "Aspecto básico sin superposición.",
        "Look basique sans superposition.",
        "Basic-Look ohne Overlay.",
        "Look basic senza sovrapposizione."
    ],
    "Visual totalmente raspado.": [
        "Completely shaved look.",
        "Aspecto completamente afeitado.",
        "Aspect complètement rasé.",
        "Komplett rasierter Look.",
        "Look completamente rasato."
    ],
    "Vitrine iluminada de parede para exibir até 6 troféus conquistados.": [
        "Illuminated wall showcase to display up to 6 trophies won.",
        "Vitrina de pared iluminada para exponer hasta 6 trofeos ganados.",
        "Vitrine murale lumineuse permettant d'afficher jusqu'à 6 trophées gagnés.\nVictoire",
        "Beleuchtete Wandvitrine zur Präsentation von bis zu 6 gewonnenen Trophäen.",
        "Vetrina da parete illuminata per esporre fino a 6 trofei vinti."
    ],
    "Xadrez Clássico": [
        "Classic Checkerboard",
        "Cuadrícula clásica",
        "Damier classique",
        "Klassisches Schachbrett",
        "Scacchiera classica"
    ],
    "Óculos": [
        "Glasses",
        "Gafas",
        "Lunettes",
        "Brille",
        "Occhiali"
    ],
    "Apoio Ko-fi": [
        "Support Ko-fi",
        "Soporte Ko-Fi",
        "Supporte Ko-fi",
        "Unterstützt Ko-Fi",
        "Supporto Ko-fi"
    ],
    "Apoio ao Projeto (Stripe)": [
        "Project Support (Stripe)",
        "Soporte de proyecto (Stripe)",
        "Support de projet (Stripe)",
        "Projektunterstützung (Stripe)",
        "Supporto al progetto (striscia)"
    ],
    "Compra na Loja do Loft": [
        "Purchase at the Loft Store",
        "Compra en la Tienda Loft",
        "Achat au Loft Store",
        "Kauf im Loft Store",
        "Acquisto presso il Loft Store"
    ],
    "Copa PSBox Kart": [
        "Cup PSBox Kart",
        "Copa PSBox Kart",
        "Coupe PSBox Kart",
        "Tasse PSBox Kart",
        "Coppa PSBox Kart"
    ],
    "Duelo PSBox TCG": [
        "Duel PSBox TCG",
        "Duelo PSBox TCG",
        "Duel PSBox TCG",
        "Duell PSBox TCG",
        "Duello PSBox TCG"
    ],
    "Duelo Online PSBox TCG (Casual)": [
        "Online Duel PSBox TCG (Casual)",
        "Duelo Online PSBox TCG (Casual)",
        "Duel en ligne PSBox TCG (Casual)",
        "Online-Duell PSBox TCG (Casual)",
        "Duello Online PSBox TCG (Casual)"
    ],
    "Estorno de Pagamento (Stripe)": [
        "Payment Reversal (Stripe)",
        "Reversión de pago (banda)",
        "Annulation de paiement (Stripe)",
        "Zahlungsstornierung (Stripe)",
        "Storno del pagamento (striscia)"
    ],
    "Pacote Inicial do Loft": [
        "Loft Starter Pack",
        "Paquete de inicio Loft",
        "Pack de démarrage Loft",
        "Loft-Starterpaket",
        "Pacchetto iniziale Loft"
    ],
    "Pacote de Booster TCG": [
        "Booster Pack TCG",
        "Paquete de refuerzo TCG",
        "Booster Pack TCG",
        "Booster Pack TCG",
        "Pacchetto booster TCG"
    ],
    "Carta da Vitrine Semanal TCG": [
        "Weekly TCG Showcase Card",
        "Carta de la Vitrina Semanal TCG",
        "Carte de la Vitrine Hebdo TCG",
        "Karte der TCG-Wochenvitrine",
        "Carta della Vetrina Settimanale TCG"
    ],
    "Roleta diária": [
        "Daily wheel",
        "Ruleta diaria",
        "Roue quotidienne",
        "Tägliches Glücksrad",
        "Ruota giornaliera"
    ],
    "Girou a roleta diária": [
        "Spun the daily wheel",
        "Giró la ruleta diaria",
        "A tourné la roue quotidienne",
        "Hat am täglichen Glücksrad gedreht",
        "Ha girato la ruota giornaliera"
    ],
    "Venda de Item": [
        "Item Sale",
        "Venta de artículos",
        "Vente d'articles",
        "Artikelverkauf",
        "Articolo in saldo"
    ],
    "Vitória no PSBox Cards (UNO)": [
        "Victory on PSBox Cards (UNO)",
        "Victoria en tarjetas PSBox (UNO)",
        "sur les cartes PSBox (UNO)\nVictoire",
        "Sieg auf PSBox-Karten (UNO)",
        "Vittoria su carte PSBox (UNO)"
    ],
    "Vitória no PSBox Poker": [
        "Victory at PSBox Poker",
        "Victoria en PSBox Poker",
        "au poker PSBox",
        "Sieg bei PSBox Poker",
        "Vittoria al poker PSBox"
    ],
    "%1 partida": [
        "%1 match",
        "%1 partida",
        "%1 partie",
        "%1 Partie",
        "%1 partita"
    ],
    "%1 partidas": [
        "%1 matches",
        "%1 partidas",
        "%1 parties",
        "%1 Partien",
        "%1 partite"
    ],
    "Full art": [
        "Full art",
        "Arte completo",
        "Illustration intégrale",
        "Vollbildmotiv",
        "Illustrazione a tutta carta"
    ],
    "Acólito da Luz": [
        "Acolyte of Light",
        "Acólito de la Luz",
        "Acolyte de la lumière",
        "Akolyth des Lichts",
        "Accolito della Luce"
    ],
    "Alabarda de Cristal": [
        "Crystal Halberd",
        "Alabarda de Cristal",
        "Hallebarde de cristal",
        "Kristallhellebarde",
        "Alabarda di Cristallo"
    ],
    "Alquimista Noturno": [
        "Night Alchemist",
        "Alquimista Nocturno",
        "Alchimiste nocturne",
        "Nachtalchemist",
        "Alchimista Notturno"
    ],
    "Ancião Ente das Raízes": [
        "Elder Root Treant",
        "Ent Anciano de las Raíces",
        "Ancien sylvanien des racines",
        "Uralter Wurzelent",
        "Antico Ent delle Radici"
    ],
    "Aprendiz Glacial": [
        "Glacial Apprentice",
        "Aprendiz Glacial",
        "Apprenti glaciaire",
        "Gletscherlehrling",
        "Apprendista Glaciale"
    ],
    "Arco dos Antigos": [
        "Bow of the Ancients",
        "Arco de los Antiguos",
        "Arc des anciens",
        "Bogen der Ahnen",
        "Arco degli Antichi"
    ],
    "Armadilha de Espinhos": [
        "Thorn Trap",
        "Trampa de Espinas",
        "Piège d’épines",
        "Dornenfalle",
        "Trappola di Spine"
    ],
    "Arqueiro Élfico": [
        "Elven Archer",
        "Arquero Élfico",
        "Archer elfique",
        "Elfenbogenschütze",
        "Arciere Elfico"
    ],
    "Assassina do Eclipse": [
        "Eclipse Assassin",
        "Asesina del Eclipse",
        "Assassine de l’éclipse",
        "Assassinin der Finsternis",
        "Assassina dell’Eclissi"
    ],
    "Batedor da Copa": [
        "Canopy Scout",
        "Explorador de las Copas",
        "Éclaireur de la canopée",
        "Baumkronenspäher",
        "Esploratore delle Chiome"
    ],
    "Batedor Ígneo": [
        "Flame Scout",
        "Explorador Ígneo",
        "Éclaireur igné",
        "Flammenspäher",
        "Esploratore Igneo"
    ],
    "Berserker Rubro": [
        "Crimson Berserker",
        "Berserker Carmesí",
        "Berserker écarlate",
        "Karmesinberserker",
        "Berserker Cremisi"
    ],
    "Bola de Fogo": [
        "Fireball",
        "Bola de Fuego",
        "Boule de feu",
        "Feuerball",
        "Palla di Fuoco"
    ],
    "Bosque Ancestral": [
        "Ancestral Grove",
        "Arboleda Ancestral",
        "Bosquet ancestral",
        "Ahnenhain",
        "Bosco Ancestrale"
    ],
    "Brotar Mana": [
        "Mana Sprout",
        "Brote de Maná",
        "Pousse de mana",
        "Manaspross",
        "Germoglio di Mana"
    ],
    "Bruxo do Vazio": [
        "Void Warlock",
        "Brujo del Vacío",
        "Sorcier du vide",
        "Hexer der Leere",
        "Stregone del Vuoto"
    ],
    "Bênção da Alvorada": [
        "Daybreak Blessing",
        "Bendición del Alba",
        "Bénédiction de l’aube",
        "Segen der Morgenröte",
        "Benedizione dell’Alba"
    ],
    "Campeão da Coroa": [
        "Champion of the Crown",
        "Campeón de la Corona",
        "Champion de la couronne",
        "Champion der Krone",
        "Campione della Corona"
    ],
    "Canalizar Brasas": [
        "Channel Embers",
        "Canalizar Brasas",
        "Canaliser les braises",
        "Glut kanalisieren",
        "Canalizza le Braci"
    ],
    "Canalizar Fluxo": [
        "Channel the Flow",
        "Canalizar la Corriente",
        "Canaliser le courant",
        "Strömung kanalisieren",
        "Canalizza il Flusso"
    ],
    "Capa das Sombras": [
        "Cloak of Shadows",
        "Capa de las Sombras",
        "Cape des ombres",
        "Schattenumhang",
        "Mantello delle Ombre"
    ],
    "Catedral da Aurora": [
        "Dawn Cathedral",
        "Catedral del Alba",
        "Cathédrale de l’aube",
        "Kathedrale der Morgenröte",
        "Cattedrale dell’Alba"
    ],
    "Cavaleiro Sombrio": [
        "Dark Knight",
        "Caballero Oscuro",
        "Chevalier sombre",
        "Dunkler Ritter",
        "Cavaliere Oscuro"
    ],
    "Cavaleiro Templário": [
        "Templar Knight",
        "Caballero Templario",
        "Chevalier templier",
        "Tempelritter",
        "Cavaliere Templare"
    ],
    "Cavaleiro da Geada Eterna": [
        "Knight of Eternal Frost",
        "Caballero de la Escarcha Eterna",
        "Chevalier du givre éternel",
        "Ritter des ewigen Frosts",
        "Cavaliere del Gelo Eterno"
    ],
    "Cavaleiro das Cinzas": [
        "Ash Knight",
        "Caballero de las Cenizas",
        "Chevalier des cendres",
        "Aschenritter",
        "Cavaliere delle Ceneri"
    ],
    "Caçadora da Floresta": [
        "Forest Huntress",
        "Cazadora del Bosque",
        "Chasseresse de la forêt",
        "Waldjägerin",
        "Cacciatrice della Foresta"
    ],
    "Centauro Lanceiro": [
        "Centaur Lancer",
        "Centauro Lancero",
        "Lancier centaure",
        "Zentaurenlanzer",
        "Lanciere Centauro"
    ],
    "Cidadela Glacial": [
        "Glacial Citadel",
        "Ciudadela Glacial",
        "Citadelle glaciaire",
        "Gletscherzitadelle",
        "Cittadella Glaciale"
    ],
    "Couraça de Gelo": [
        "Ice Cuirass",
        "Coraza de Hielo",
        "Cuirasse de glace",
        "Eispanzer",
        "Corazza di Ghiaccio"
    ],
    "Criomante Real": [
        "Royal Cryomancer",
        "Criomante Real",
        "Cryomancien royal",
        "Königlicher Kryomant",
        "Criomante Reale"
    ],
    "Cripta das Sombras": [
        "Crypt of Shadows",
        "Cripta de las Sombras",
        "Crypte des ombres",
        "Schattengruft",
        "Cripta delle Ombre"
    ],
    "Cão Infernal": [
        "Hellhound",
        "Sabueso Infernal",
        "Molosse infernal",
        "Höllenhund",
        "Segugio Infernale"
    ],
    "Despertar da Floresta": [
        "Forest Awakening",
        "Despertar del Bosque",
        "Éveil de la forêt",
        "Erwachen des Waldes",
        "Risveglio della Foresta"
    ],
    "Diabrete de Brasa": [
        "Ember Imp",
        "Diablillo de las Brasas",
        "Diablotin des braises",
        "Glutwicht",
        "Diavoletto della Brace"
    ],
    "Druida da Lua Verde": [
        "Green Moon Druid",
        "Druida de la Luna Verde",
        "Druide de la lune verte",
        "Druide des grünen Mondes",
        "Druido della Luna Verde"
    ],
    "Elemental de Nevasca": [
        "Blizzard Elemental",
        "Elemental de Ventisca",
        "Élémentaire du blizzard",
        "Blizzardelementar",
        "Elementale della Bufera"
    ],
    "Elmo do Guardião": [
        "Guardian’s Helm",
        "Yelmo del Guardián",
        "Heaume du gardien",
        "Wächterhelm",
        "Elmo del Guardiano"
    ],
    "Emboscada Sombria": [
        "Shadow Ambush",
        "Emboscada Sombría",
        "Embuscade de l’ombre",
        "Schattenhinterhalt",
        "Imboscata d’Ombra"
    ],
    "Energia Sombria": [
        "Shadow Energy",
        "Energía de Sombra",
        "Énergie d’ombre",
        "Schattenenergie",
        "Energia Ombra"
    ],
    "Energia da Luz": [
        "Light Energy",
        "Energía de Luz",
        "Énergie de lumière",
        "Lichtenergie",
        "Energia Luce"
    ],
    "Energia da Natureza": [
        "Nature Energy",
        "Energía de Naturaleza",
        "Énergie de nature",
        "Naturenergie",
        "Energia Natura"
    ],
    "Energia de Fogo": [
        "Fire Energy",
        "Energía de Fuego",
        "Énergie de feu",
        "Feuerenergie",
        "Energia Fuoco"
    ],
    "Energia de Gelo": [
        "Ice Energy",
        "Energía de Hielo",
        "Énergie de glace",
        "Eisenergie",
        "Energia Ghiaccio"
    ],
    "Escudeiro do Reino": [
        "Squire of the Realm",
        "Escudero del Reino",
        "Écuyer du royaume",
        "Knappe des Königreichs",
        "Scudiero del Regno"
    ],
    "Escudo Divino": [
        "Divine Shield",
        "Escudo Divino",
        "Bouclier divin",
        "Gottesschild",
        "Scudo Divino"
    ],
    "Escudo de Carvalho": [
        "Oak Shield",
        "Escudo de Roble",
        "Bouclier de chêne",
        "Eichenschild",
        "Scudo di Quercia"
    ],
    "Espada Vorpal Runada": [
        "Runic Vorpal Sword",
        "Espada Vorpal Rúnica",
        "Épée vorpale runique",
        "Runenverziertes Vorpalschwert",
        "Spada Vorpal Runica"
    ],
    "Espectro da Masmorra": [
        "Dungeon Specter",
        "Espectro de la Mazmorra",
        "Spectre du donjon",
        "Kerkergeist",
        "Spettro delle Segrete"
    ],
    "Espelho Gélido": [
        "Frost Mirror",
        "Espejo Gélido",
        "Miroir de givre",
        "Frostspiegel",
        "Specchio Gelido"
    ],
    "Espião da Guilda": [
        "Guild Spy",
        "Espía del Gremio",
        "Espion de la guilde",
        "Gildenspion",
        "Spia della Gilda"
    ],
    "Explosão Rúnica": [
        "Runic Explosion",
        "Explosión Rúnica",
        "Explosion runique",
        "Runenexplosion",
        "Esplosione Runica"
    ],
    "Fada do Orvalho": [
        "Dew Fairy",
        "Hada del Rocío",
        "Fée de la rosée",
        "Taufee",
        "Fata della Rugiada"
    ],
    "Ferreiro de Guerra": [
        "Warsmith",
        "Herrero de Guerra",
        "Forgeron de guerre",
        "Kriegsschmied",
        "Fabbro di Guerra"
    ],
    "Forja dos Anões": [
        "Dwarven Forge",
        "Forja de los Enanos",
        "Forge des nains",
        "Zwergenschmiede",
        "Forgia dei Nani"
    ],
    "Fênix das Brasas": [
        "Ember Phoenix",
        "Fénix de las Brasas",
        "Phénix des braises",
        "Glutphönix",
        "Fenice delle Braci"
    ],
    "Fúria Selvagem": [
        "Wild Fury",
        "Furia Salvaje",
        "Fureur sauvage",
        "Wilde Wut",
        "Furia Selvaggia"
    ],
    "Glacius, Leviatã": [
        "Glacius, Leviathan",
        "Glacius, Leviatán",
        "Glacius, léviathan",
        "Glacius, der Leviathan",
        "Glacius, Leviatano"
    ],
    "Goblin Saqueador": [
        "Goblin Raider",
        "Goblin Saqueador",
        "Gobelin pillard",
        "Goblinplünderer",
        "Goblin Predone"
    ],
    "Golem de Musgo": [
        "Moss Golem",
        "Gólem de Musgo",
        "Golem de mousse",
        "Moosgolem",
        "Golem di Muschio"
    ],
    "Grifo Real": [
        "Royal Griffin",
        "Grifo Real",
        "Griffon royal",
        "Königsgreif",
        "Grifone Reale"
    ],
    "Grão-Clérigo da Alvorada": [
        "High Cleric of Daybreak",
        "Sumo Clérigo del Alba",
        "Grand clerc de l’aube",
        "Hohepriester der Morgenröte",
        "Gran Chierico dell’Alba"
    ],
    "Guardião do Fiorde": [
        "Fjord Guardian",
        "Guardián del Fiordo",
        "Gardien du fjord",
        "Fjordwächter",
        "Guardiano del Fiordo"
    ],
    "Gárgula de Obsidiana": [
        "Obsidian Gargoyle",
        "Gárgola de Obsidiana",
        "Gargouille d’obsidienne",
        "Obsidiangargoyle",
        "Gargolla di Ossidiana"
    ],
    "Ignis, Dragão Rubro": [
        "Ignis, Crimson Dragon",
        "Ignis, Dragón Carmesí",
        "Ignis, dragon écarlate",
        "Ignis, der Karmesindrache",
        "Ignis, Drago Cremisi"
    ],
    "Julgamento Solar": [
        "Solar Judgment",
        "Juicio Solar",
        "Jugement solaire",
        "Sonnenurteil",
        "Giudizio Solare"
    ],
    "Ladino da Taverna": [
        "Tavern Rogue",
        "Pícaro de la Taberna",
        "Voleur de la taverne",
        "Tavernenschurke",
        "Furfante della Taverna"
    ],
    "Lança Flamejante": [
        "Flaming Spear",
        "Lanza Llameante",
        "Lance enflammée",
        "Flammenspeer",
        "Lancia Fiammeggiante"
    ],
    "Lich Necromante": [
        "Necromancer Lich",
        "Liche Nigromante",
        "Liche nécromancienne",
        "Nekromantenlich",
        "Lich Negromante"
    ],
    "Lobo da Mata": [
        "Woodland Wolf",
        "Lobo del Bosque",
        "Loup des bois",
        "Waldwolf",
        "Lupo dei Boschi"
    ],
    "Mago das Runas Gélidas": [
        "Frostrune Mage",
        "Mago de las Runas Gélidas",
        "Mage des runes de givre",
        "Frostrunenmagier",
        "Mago delle Rune Gelide"
    ],
    "Malakor, Rei Umbral": [
        "Malakor, Shadow King",
        "Malakor, Rey Umbrío",
        "Malakor, roi des ombres",
        "Malakor, der Schattenkönig",
        "Malakor, Re delle Ombre"
    ],
    "Manto de Escamas Rubras": [
        "Crimson Scale Mantle",
        "Manto de Escamas Carmesíes",
        "Manteau d’écailles écarlates",
        "Karmesinschuppenmantel",
        "Manto di Scaglie Cremisi"
    ],
    "Martelo da Alvorada": [
        "Daybreak Hammer",
        "Martillo del Alba",
        "Marteau de l’aube",
        "Hammer der Morgenröte",
        "Martello dell’Alba"
    ],
    "Monge do Templo": [
        "Temple Monk",
        "Monje del Templo",
        "Moine du temple",
        "Tempelmönch",
        "Monaco del Tempio"
    ],
    "Morcego das Criptas": [
        "Crypt Bat",
        "Murciélago de las Criptas",
        "Chauve-souris des cryptes",
        "Gruftfledermaus",
        "Pipistrello delle Cripte"
    ],
    "Náiade da Nascente": [
        "Spring Naiad",
        "Náyade del Manantial",
        "Naïade de la source",
        "Quellnajade",
        "Naiade della Sorgente"
    ],
    "Oração Restauradora": [
        "Restorative Prayer",
        "Oración Reparadora",
        "Prière réparatrice",
        "Gebet der Heilung",
        "Preghiera Ristoratrice"
    ],
    "Paladino da Aurora": [
        "Dawn Paladin",
        "Paladín del Alba",
        "Paladin de l’aube",
        "Paladin der Morgenröte",
        "Paladino dell’Alba"
    ],
    "Patrulheiro Glacial": [
        "Glacial Ranger",
        "Explorador Glacial",
        "Rôdeur glaciaire",
        "Gletscherläufer",
        "Ranger Glaciale"
    ],
    "Pinguim Escudeiro": [
        "Penguin Squire",
        "Pingüino Escudero",
        "Pingouin écuyer",
        "Pinguinknappe",
        "Pinguino Scudiero"
    ],
    "Piromante da Torre": [
        "Tower Pyromancer",
        "Piromante de la Torre",
        "Pyromancien de la tour",
        "Turmpyromant",
        "Piromante della Torre"
    ],
    "Raio Congelante": [
        "Freezing Ray",
        "Rayo Congelante",
        "Rayon de givre",
        "Froststrahl",
        "Raggio Congelante"
    ],
    "Ritual de Ressurreição": [
        "Resurrection Ritual",
        "Ritual de Resurrección",
        "Rituel de résurrection",
        "Auferstehungsritual",
        "Rituale di Resurrezione"
    ],
    "Sabedoria Arcana": [
        "Arcane Wisdom",
        "Sabiduría Arcana",
        "Sagesse arcanique",
        "Arkane Weisheit",
        "Saggezza Arcana"
    ],
    "Sacerdotisa da Chama Branca": [
        "Priestess of the White Flame",
        "Sacerdotisa de la Llama Blanca",
        "Prêtresse de la flamme blanche",
        "Priesterin der weißen Flamme",
        "Sacerdotessa della Fiamma Bianca"
    ],
    "Salamandra Flamejante": [
        "Blazing Salamander",
        "Salamandra Llameante",
        "Salamandre flamboyante",
        "Flammensalamander",
        "Salamandra Fiammeggiante"
    ],
    "Senhor da Forja Vulcânica": [
        "Lord of the Volcanic Forge",
        "Señor de la Forja Volcánica",
        "Seigneur de la forge volcanique",
        "Herr der Vulkanesse",
        "Signore della Forgia Vulcanica"
    ],
    "Sentinela Alada": [
        "Winged Sentinel",
        "Centinela Alado",
        "Sentinelle ailée",
        "Geflügelte Wache",
        "Sentinella Alata"
    ],
    "Seraphina, Arcanjo": [
        "Seraphina, Archangel",
        "Seraphina, Arcángel",
        "Seraphina, archange",
        "Seraphina, Erzengel",
        "Seraphina, Arcangelo"
    ],
    "Sereia das Correntes": [
        "Mermaid of the Currents",
        "Sirena de las Corrientes",
        "Sirène des courants",
        "Meerjungfrau der Strömungen",
        "Sirena delle Correnti"
    ],
    "Sifão Sombrio": [
        "Shadow Siphon",
        "Sifón Sombrío",
        "Siphon d’ombre",
        "Schattensiphon",
        "Sifone d’Ombra"
    ],
    "Sylvanus, Guardião": [
        "Sylvanus, Guardian",
        "Sylvanus, Guardián",
        "Sylvanus, gardien",
        "Sylvanus, der Wächter",
        "Sylvanus, Guardiano"
    ],
    "Tempestade de Meteoros": [
        "Meteor Storm",
        "Tormenta de Meteoros",
        "Tempête de météores",
        "Meteorsturm",
        "Tempesta di Meteore"
    ],
    "Toque Macabro": [
        "Macabre Touch",
        "Toque Macabro",
        "Toucher macabre",
        "Makabre Berührung",
        "Tocco Macabro"
    ],
    "Urso Pardo Ancestral": [
        "Ancestral Brown Bear",
        "Oso Pardo Ancestral",
        "Ours brun ancestral",
        "Ahnenbraunbär",
        "Orso Bruno Ancestrale"
    ],
    "Urso Polar Rúnico": [
        "Runic Polar Bear",
        "Oso Polar Rúnico",
        "Ours polaire runique",
        "Runeneisbär",
        "Orso Polare Runico"
    ],
    "Valquíria Solar": [
        "Solar Valkyrie",
        "Valquiria Solar",
        "Valkyrie solaire",
        "Sonnenwalküre",
        "Valchiria Solare"
    ],
    "Vampiro Nobre": [
        "Noble Vampire",
        "Vampiro Noble",
        "Vampire noble",
        "Adelsvampir",
        "Vampiro Nobile"
    ],
    "Águia Dourada": [
        "Golden Eagle",
        "Águila Dorada",
        "Aigle doré",
        "Goldadler",
        "Aquila Dorata"
    ],
    "Feedbacks": [
        "Feedback",
        "Comentarios",
        "Avis",
        "Feedback",
        "Feedback"
    ],
    "Feedbacks dos jogadores": [
        "Player feedback",
        "Comentarios de jugadores",
        "Avis des joueurs",
        "Spieler-Feedback",
        "Feedback dei giocatori"
    ],
    "%1 em aberto": [
        "%1 open",
        "%1 abiertos",
        "%1 ouverts",
        "%1 offen",
        "%1 aperti"
    ],
    "Feedbacks enviados": [
        "Submitted feedback",
        "Comentarios enviados",
        "Avis envoyés",
        "Gesendetes Feedback",
        "Feedback inviati"
    ],
    "Sugestão": [
        "Suggestion",
        "Sugerencia",
        "Suggestion",
        "Vorschlag",
        "Suggerimento"
    ],
    "Problema / Bug": [
        "Issue / Bug",
        "Problema / Error",
        "Problème / Bug",
        "Problem / Bug",
        "Problema / Bug"
    ],
    "Economia / Jogos": [
        "Economy / Games",
        "Economía / Juegos",
        "Économie / Jeux",
        "Wirtschaft / Spiele",
        "Economia / Giochi"
    ],
    "Elogio / Outro": [
        "Praise / Other",
        "Elogio / Otro",
        "Compliment / Autre",
        "Lob / Sonstiges",
        "Elogio / Altro"
    ],
    "Abertos": [
        "Open",
        "Abiertos",
        "Ouverts",
        "Offen",
        "Aperti"
    ],
    "Arquivados": [
        "Archived",
        "Archivados",
        "Archivés",
        "Archiviert",
        "Archiviati"
    ],
    "Total recebidos": [
        "Total received",
        "Total recibidos",
        "Total reçus",
        "Gesamt erhalten",
        "Totale ricevuti"
    ],
    "Categoria": [
        "Category",
        "Categoría",
        "Catégorie",
        "Kategorie",
        "Categoria"
    ],
    "Mensagem": [
        "Message",
        "Mensaje",
        "Message",
        "Nachricht",
        "Messaggio"
    ],
    "Nenhum feedback enviado.": [
        "No feedback submitted.",
        "Ningún comentario enviado.",
        "Aucun avis envoyé.",
        "Kein Feedback gesendet.",
        "Nessun feedback inviato."
    ],
    "Nenhum feedback para os filtros selecionados.": [
        "No feedback matches the selected filters.",
        "No hay comentarios para los filtros seleccionados.",
        "Aucun avis pour les filtres sélectionnés.",
        "Kein Feedback für die gewählten Filter.",
        "Nessun feedback per i filtri selezionati."
    ],
    "Em aberto": [
        "Open",
        "Abierto",
        "Ouvert",
        "Offen",
        "Aperto"
    ],
    "Arquivado": [
        "Archived",
        "Archivado",
        "Archivé",
        "Archiviert",
        "Archiviato"
    ],
    "Arquivar": [
        "Archive",
        "Archivar",
        "Archiver",
        "Archivieren",
        "Archivia"
    ],
    "Reabrir": [
        "Reopen",
        "Reabrir",
        "Rouvrir",
        "Wieder öffnen",
        "Riapri"
    ],
    "Estado": [
        "Status",
        "Estado",
        "Statut",
        "Status",
        "Stato"
    ],
    "Aplicar filtros": [
        "Apply filters",
        "Aplicar filtros",
        "Appliquer les filtres",
        "Filter anwenden",
        "Applica filtri"
    ],
    "Formulário inválido.": [
        "Invalid form.",
        "Formulario no válido.",
        "Formulaire invalide.",
        "Ungültiges Formular.",
        "Modulo non valido."
    ]
}


def select_language(header):
    choices = []
    for value in header[:1024].split(","):
        code, _, quality = value.strip().partition(";")
        code = code.split("-", 1)[0].lower()
        if code not in (*LANGUAGES, "pt"):
            continue
        try:
            weight = float(quality.strip().removeprefix("q=")) if quality else 1
        except ValueError:
            continue
        if 0 < weight <= 1:
            choices.append((weight, code))
    code = max(choices, key=lambda pair: pair[0])[1] if choices else "pt"
    return "pt-BR" if code == "pt" else code


def tr(source):
    code = language.get()
    translations = MESSAGES.get(source)
    return translations[LANGUAGES.index(code)] if translations and code in LANGUAGES else source
