    // Every message Hleb stops the player with: what happened, what to do, and buttons that do it.
    // The first button is the one to press. Drawn and answered in notice_view.inc.
    struct Notice
    {
        std::wstring title, body, detail;   // detail: small print (codes, file names)
        std::vector<std::wstring> buttons;
    };
    // Shown over Hleb's window, or in a small window of its own when that is closed. Returns the button
    // pressed (0 first), -1 for Esc. Without a window to show (--save-slot and the like): -1 at once.
    int Ask(const Notice& n);
    bool g_noticesOn = false;

    // The {} in a text, replaced.
    std::wstring Fill(std::wstring text, const std::wstring& what)
    {
        if (const auto at = text.find(L"{}"); at != std::wstring::npos)
            text.replace(at, 2, what);
        return text;
    }
    const wchar_t* CloseText() { return T(L"Close", L"Fermer"); }
    const wchar_t* NotNowText() { return T(L"Not now", L"Pas maintenant"); }

    namespace notices
    {
        // --- Before the game starts ---
        Notice PascalNeeded()
        {
            return { T(L"One more thing to install", L"Encore une chose à installer"),
                     T(L"Your graphics card can run this game with PascalVODKA, an emulator made for GTX 10 cards. Hleb can install it now.",
                       L"Votre carte graphique peut faire tourner ce jeu avec PascalVODKA, un émulateur conçu pour les cartes GTX 10. Hleb peut l'installer maintenant."),
                     {}, { Fill(T(L"Install {}", L"Installer {}"), L"PascalVODKA"), NotNowText() } };
        }
        Notice NoEmulator(const std::wstring& name)
        {
            return { T(L"One more thing to install", L"Encore une chose à installer"),
                     T(L"The game needs an emulator to run on a PC. Hleb can install the one that fits your graphics card.",
                       L"Le jeu a besoin d'un émulateur pour tourner sur PC. Hleb peut installer celui qui convient à votre carte graphique."),
                     {}, { Fill(T(L"Install {}", L"Installer {}"), name), T(L"Let me choose", L"Choisir moi-même") } };
        }
        Notice CardCannot(const std::wstring& gpu, const std::wstring& missing, const std::wstring& misfit)
        {
            return { T(L"This graphics card can't run the game", L"Cette carte graphique ne peut pas faire tourner le jeu"),
                     Fill(T(L"{} lacks features the game needs. It runs on NVIDIA RTX 20 and newer, AMD RX 6000 and newer, and Intel Arc.",
                            L"Il manque à la {} des fonctions nécessaires au jeu. Il tourne sur NVIDIA RTX 20 et plus récentes, AMD RX 6000 et plus récentes, et Intel Arc."), gpu),
                     std::wstring(T(L"Missing: ", L"Manque : ")) + missing +
                         (misfit.empty() ? L"" : L"\n" + std::wstring(T(L"PascalVODKA can't help: ", L"PascalVODKA ne peut pas aider : ")) + misfit),
                     { CloseText(), T(L"Start anyway", L"Lancer quand même") } };
        }
        Notice EmulatorIncomplete(const std::wstring& name, const std::wstring& files, bool canInstall)
        {
            return { Fill(T(L"{} is missing files", L"Il manque des fichiers à {}"), name),
                     T(L"Without them the game can't draw its world. Installing the emulator again brings them back.",
                       L"Sans eux, le jeu ne peut pas afficher son monde. Réinstaller l'émulateur les remet en place."),
                     files, { canInstall ? T(L"Install again", L"Réinstaller") : T(L"Open its folder", L"Ouvrir son dossier"), NotNowText() } };
        }
        Notice OldDriver(const std::wstring& version)
        {
            return { T(L"Update your NVIDIA driver", L"Mettez à jour votre pilote NVIDIA"),
                     Fill(T(L"Yours is {}. On a GTX 10 card, a player had frequent crashes with a 560 driver and none with 582.78. Install 582.78 or newer.",
                            L"Le vôtre est le {}. Sur une carte GTX 10, un joueur avait des plantages fréquents avec un pilote 560 et aucun avec le 582.78. Installez le 582.78 ou plus récent."), version),
                     {}, { T(L"Get the driver", L"Obtenir le pilote"), T(L"Play anyway", L"Jouer quand même") } };
        }
        Notice DriverCacheFull()   // Linux only (DriverCacheAllowsStart)
        {
            return { T(L"The shader cache is full", L"Le cache des shaders est plein"),
                     T(L"NVIDIA's Linux driver can't find anything it saved past 4 GB, so the game prepares the same shaders at every start. Delete that cache and the next start is long once, then short again.",
                       L"Le pilote Linux de NVIDIA ne retrouve rien de ce qu'il enregistre au-delà de 4 Go : le jeu prépare les mêmes shaders à chaque lancement. Supprimez ce cache : le prochain lancement sera long une fois, puis de nouveau court."),
                     {}, { T(L"Delete the cache", L"Supprimer le cache"), NotNowText() } };
        }
        Notice SlowWine()   // Linux only (WineAllowsStart)
        {
            return { T(L"This Wine is slow for the game", L"Ce Wine est lent pour le jeu"),
                     T(L"This Wine passes every wait between the game's threads through another process, which costs about a third of the frame rate. Use GE-Proton with WINEFSYNC=1, or a Linux kernel with ntsync (6.14 or newer).",
                       L"Ce Wine fait passer chaque attente entre les threads du jeu par un autre processus, ce qui coûte environ un tiers des images par seconde. Utilisez GE-Proton avec WINEFSYNC=1, ou un noyau Linux avec ntsync (6.14 ou plus récent)."),
                     {}, { T(L"Play anyway", L"Jouer quand même"), NotNowText() } };
        }
        Notice ShaderMemory()
        {
            return { T(L"Prevent a known crash", L"Éviter un plantage connu"),
                     T(L"Your NVIDIA driver gives the game only a little memory for shaders, which can make it crash. Hleb can raise it, for this game only. Windows will ask for permission.",
                       L"Votre pilote NVIDIA donne au jeu peu de mémoire pour les shaders, ce qui peut le faire planter. Hleb peut l'augmenter, pour ce jeu seulement. Windows demandera votre accord."),
                     {}, { T(L"Raise it", L"Augmenter"), NotNowText() } };
        }
        Notice GameNotFound()
        {
            return { T(L"Where is the game?", L"Où est le jeu ?"),
                     T(L"Hleb couldn't find it on this PC. Choose the folder that has game_scarlett_master.exe in it.",
                       L"Hleb ne l'a pas trouvé sur ce PC. Choisissez le dossier qui contient game_scarlett_master.exe."),
                     {}, { T(L"Choose the folder", L"Choisir le dossier"), T(L"Search again", L"Chercher à nouveau") } };
        }
        Notice GameMoved()
        {
            Notice n = GameNotFound();
            n.title = T(L"The game isn't there anymore", L"Le jeu n'est plus là");
            n.body = T(L"It was moved or deleted. Choose its new folder, or let Hleb search this PC again.",
                       L"Il a été déplacé ou supprimé. Choisissez son nouveau dossier, ou laissez Hleb chercher à nouveau sur ce PC.");
            return n;
        }
        Notice WrongFolder()
        {
            return { T(L"The game isn't in that folder", L"Le jeu n'est pas dans ce dossier"),
                     T(L"Choose the folder that has game_scarlett_master.exe in it.", L"Choisissez le dossier qui contient game_scarlett_master.exe."),
                     {}, { T(L"Choose another", L"En choisir un autre"), CloseText() } };
        }
        Notice DataNotLinked()
        {
            return { T(L"The game's files can't be linked", L"Impossible de lier les fichiers du jeu"),
                     T(L"Hleb makes a link to the game in its own folder, and Windows refused it. Move Hleb to a folder you can write to, on an NTFS drive, then try again.",
                       L"Hleb crée un lien vers le jeu dans son propre dossier, et Windows l'a refusé. Déplacez Hleb dans un dossier où vous pouvez écrire, sur un disque NTFS, puis réessayez."),
                     L"Content\\data\\ttdb", { CloseText() } };
        }
        Notice AlreadyRunning()
        {
            return { T(L"The game is already running", L"Le jeu est déjà lancé"),
                     T(L"Close it before you start it again.", L"Fermez-le avant de le relancer."),
                     {}, { T(L"Go to the game", L"Aller au jeu"), CloseText() } };
        }
        Notice StillInstalling()
        {
            return { T(L"Still installing", L"Installation en cours"),
                     T(L"The emulator isn't ready yet. You can play as soon as it is installed.", L"L'émulateur n'est pas encore prêt. Vous pourrez jouer dès qu'il sera installé."),
                     {}, { T(L"See progress", L"Voir la progression"), CloseText() } };
        }
        Notice StartFailed(const std::wstring& exe, DWORD code)
        {
            // Access denied, a virus found, blocked by policy, blocked by Smart App Control.
            const bool blocked = code == ERROR_ACCESS_DENIED || code == 225 || code == 1260 || code == 4551;
            wchar_t why[512]{};
            FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, why, 512, nullptr);
            return { T(L"The game didn't start", L"Le jeu n'a pas démarré"),
                     Fill(blocked ? T(L"Windows or your antivirus blocked {}. Allow it there, then press Play again.", L"Windows ou votre antivirus a bloqué {}. Autorisez-le, puis relancez le jeu.")
                                  : T(L"Windows couldn't start {}. Installing the emulator again may help.", L"Windows n'a pas pu lancer {}. Réinstaller l'émulateur peut aider."), exe),
                     Fill(T(L"Error {}", L"Erreur {}"), std::to_wstring(code)) + (why[0] ? L": " + Trim(why) : std::wstring()),
                     { T(L"Open its folder", L"Ouvrir son dossier"), CloseText() } };
        }

        // --- After the game ---
        enum class CrashKind { Other, Frozen, Card, Memory };
        enum class Copied { No, Yes, Failed };   // the box's own Copy logs button
        Notice Crashed(CrashKind kind, bool autoLearns, const std::wstring& code, const std::wstring& error, Copied copied = Copied::No)
        {
            std::wstring body =
                kind == CrashKind::Frozen ? T(L"It stopped responding, so it was closed.", L"Il ne répondait plus, il a donc été fermé.")
                : kind == CrashKind::Card ? T(L"The graphics card stopped responding.", L"La carte graphique a cessé de répondre.")
                : kind == CrashKind::Memory
                    ? (autoLearns ? T(L"It ran out of memory. Hleb will use less the next time you play.", L"Il a manqué de mémoire. Hleb en utilisera moins la prochaine fois.")
                                  : T(L"It ran out of memory. Turn on Auto-optimize and Hleb will use less.", L"Il a manqué de mémoire. Activez l'optimisation auto et Hleb en utilisera moins."))
                    : T(L"It closed by itself.", L"Il s'est fermé tout seul.");
            body += std::wstring(L" ") + (copied == Copied::Yes ? T(L"Logs copied. Paste them in a chat or a message (Ctrl+V).", L"Journaux copiés. Collez-les dans une discussion ou un message (Ctrl+V).")
                                          : copied == Copied::Failed ? T(L"The logs couldn't be copied. Try again, or save a report.", L"Les journaux n'ont pas pu être copiés. Réessayez, ou enregistrez un rapport.")
                                          : T(L"You can play again now. If it keeps happening, copy the logs and paste them in a message to whoever helps you.",
                                              L"Vous pouvez rejouer maintenant. Si cela se répète, copiez les journaux et collez-les dans un message à la personne qui vous aide."));
            return { T(L"The game crashed", L"Le jeu a planté"), body,
                     Fill(T(L"Code {}", L"Code {}"), code) + (error.empty() ? L"" : L"\n" + error),
                     { T(L"Play again", L"Rejouer"), T(L"Copy logs", L"Copier les journaux"), T(L"Save a report", L"Enregistrer un rapport"), CloseText() } };
        }

        // --- Settings ---
        Notice CloseGameFirst()
        {
            return { T(L"Close the game first", L"Fermez d'abord le jeu"),
                     T(L"This can't be changed while the game is running.", L"Ceci ne peut pas être changé pendant que le jeu tourne."),
                     {}, { T(L"Go to the game", L"Aller au jeu"), CloseText() } };
        }
        Notice SaveNotSwitched()
        {
            return { T(L"The save wasn't switched", L"La sauvegarde n'a pas été changée"),
                     T(L"Another program is using one of its files. Close it, then try again. Your saves are kept.",
                       L"Un autre programme utilise un de ses fichiers. Fermez-le, puis réessayez. Vos sauvegardes sont conservées."),
                     {}, { CloseText() } };
        }
        Notice NoFullSave()
        {
            return { T(L"No 100% save yet", L"Pas encore de sauvegarde 100 %"),
                     T(L"Put one in the saves-100 folder, then switch again.", L"Placez-en une dans le dossier saves-100, puis changez à nouveau."),
                     L"Content\\saves-100", { T(L"Open the folder", L"Ouvrir le dossier"), CloseText() } };
        }
        Notice SettingsNotSaved()
        {
            return { T(L"Your settings weren't saved", L"Vos réglages n'ont pas été enregistrés"),
                     T(L"settings.ini is read-only, or another program is using it.", L"settings.ini est en lecture seule, ou un autre programme l'utilise."),
                     {}, { T(L"Try again", L"Réessayer"), CloseText() } };
        }
        Notice ReportNotSaved()
        {
            return { T(L"The report wasn't saved", L"Le rapport n'a pas été enregistré"),
                     T(L"Hleb couldn't write to its reports folder. Check that the drive has free space and that you can write there.",
                       L"Hleb n'a pas pu écrire dans son dossier de rapports. Vérifiez qu'il reste de la place sur le disque et que vous pouvez y écrire."),
                     L"Content\\reports", { CloseText() } };
        }

        // --- Emulators ---
        Notice InstallFailed(const std::wstring& name, const std::wstring& why)
        {
            return { Fill(T(L"{} wasn't installed", L"{} n'a pas été installé"), name), why, {}, { T(L"Try again", L"Réessayer"), CloseText() } };
        }
        Notice Ready(const std::wstring& name)
        {
            return { Fill(T(L"{} is ready", L"{} est prêt"), name),
                     T(L"The first start prepares the game for your graphics card. It can take a while, and the next ones are much faster.",
                       L"Le premier lancement prépare le jeu pour votre carte graphique. Cela peut être long, et les suivants sont bien plus rapides."),
                     {}, { T(L"Play", L"Jouer"), T(L"Later", L"Plus tard") } };
        }
        Notice CloseWhileInstalling()
        {
            return { T(L"Stop installing?", L"Arrêter l'installation ?"),
                     T(L"The new emulator won't be installed if you close Hleb now. The one you had stays.",
                       L"Le nouvel émulateur ne sera pas installé si vous fermez Hleb maintenant. Celui que vous aviez reste."),
                     {}, { T(L"Keep installing", L"Continuer l'installation"), T(L"Close Hleb", L"Fermer Hleb") } };
        }

        // Each one with sample words, for --snapshot.
        std::vector<std::pair<const wchar_t*, Notice>> All()
        {
            return {
                { L"pascal-needed", PascalNeeded() },
                { L"no-emulator", NoEmulator(L"Vodka") },
                { L"card-cannot", CardCannot(L"NVIDIA GeForce GTX 1050", L"mesh shaders, barycentrics (SV_Barycentrics)", L"it needs 6 GB of video memory or more") },
                { L"incomplete", EmulatorIncomplete(L"PascalVODKA 0.7.8", L"tools\\meshemu-conv.exe\ntools\\dxcompiler.dll\nD3D12\\D3D12Core.dll\nmeshemu\\skip.txt\nshader-replace", true) },
                { L"old-driver", OldDriver(L"560.94") },
                { L"shader-memory", ShaderMemory() },
                { L"driver-cache-full", DriverCacheFull() },
                { L"slow-wine", SlowWine() },
                { L"game-not-found", GameNotFound() },
                { L"game-moved", GameMoved() },
                { L"wrong-folder", WrongFolder() },
                { L"not-linked", DataNotLinked() },
                { L"running", AlreadyRunning() },
                { L"still-installing", StillInstalling() },
                { L"start-failed", StartFailed(L"vodka.exe", ERROR_ACCESS_DENIED) },
                { L"crashed", Crashed(CrashKind::Frozen, true, L"0xC0000005", L"larp: unhandled exception 0xc0000005 at larp-image-b99f876b74d4a77f.dll+0x2215c35 (write 0x0: nothing mapped there)") },
                { L"crashed-memory", Crashed(CrashKind::Memory, true, L"3", L"") },
                { L"crashed-copied", Crashed(CrashKind::Other, true, L"3", L"", Copied::Yes) },
                { L"close-game", CloseGameFirst() },
                { L"save-not-switched", SaveNotSwitched() },
                { L"no-full-save", NoFullSave() },
                { L"settings-not-saved", SettingsNotSaved() },
                { L"report-not-saved", ReportNotSaved() },
                { L"install-failed", InstallFailed(L"PascalVODKA", T(L"The download stopped. Check your internet connection, then try again.",
                                                                    L"Le téléchargement s'est arrêté. Vérifiez votre connexion internet, puis réessayez.")) },
                { L"ready", Ready(L"PascalVODKA") },
                { L"stop-installing", CloseWhileInstalling() },
            };
        }
    }
