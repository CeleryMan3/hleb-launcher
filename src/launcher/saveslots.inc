    // --- Save game (Settings): the player's own saves, or a 100% save -------------------------------
    // The game reads Content\data\7952987A\saves. A switch moves the saves in use aside, into
    // Content\saves-slots\<slot>, and brings the other slot's back: nothing is ever deleted, and each slot
    // keeps its own progress (playing on the 100% save does not touch the player's own).
    // The 100% save is put by the player in Content\saves-100 (kept as it is: the first switch plays a copy).
    // Either the game's saves folder (with its 0009000000000001 folder), or the folder of its files
    // (SARC0001~..., Player~...), at any depth.

    fs::path SavesDir() { return g_content / L"data" / kTitleId / L"saves"; }
    fs::path SlotDir(const std::wstring& slot) { return g_content / L"saves-slots" / slot; }
    fs::path FullSaveSource() { return g_content / L"saves-100"; }

    // Where the 100% save's files start, and whether that is the whole saves folder (true) or only the
    // folder of its files (false). Empty: none found.
    std::pair<fs::path, bool> FullSaveRoot()
    {
        std::error_code ec;
        const fs::path src = FullSaveSource();
        if (!fs::is_directory(src, ec))
            return {};
        for (auto it = fs::recursive_directory_iterator(src, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        {
            const std::wstring name = it->path().filename().wstring();
            if (it->is_directory(ec) && name.rfind(L"00090000", 0) == 0)
                return { it->path().parent_path(), true };
            if (name.rfind(L"SARC", 0) == 0 || name.rfind(L"Player~", 0) == 0)
                return { it->path().parent_path(), false };
        }
        return {};
    }

    bool HasFullSave() { return !FullSaveRoot().first.empty(); }

    // The 100% save copied in as the saves folder the game reads (`to`).
    bool CopyFullSave(const fs::path& to)
    {
        const auto [root, whole] = FullSaveRoot();
        if (root.empty())
            return false;
        std::error_code ec;
        const fs::path dest = whole ? to : to / L"0009000000000001" / L"00000000-0000-0000-0000-00007952987a";
        fs::create_directories(dest, ec);
        fs::copy(root, dest, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        return !ec;
    }

    // Moves the saves in use aside and brings `to`'s in. The game must be closed.
    // A slot is the game's saves AND storage folders (storage holds files tied to the progress; LarpCity's
    // maintainers: a profile is both, larp #1368 #428 #831): Content\saves-slots\<slot>\saves and \storage.
    // A slot parked by an older Hleb (the saves folder alone) is still brought back.
    bool SwitchSaveSlot(const std::wstring& to)
    {
        if (to == g_saveSlot)
            return true;
        if (FindGamePid())
        {
            g_status = T(L"Close the game before changing the save.", L"Fermez le jeu avant de changer de sauvegarde.");
            return false;
        }
        std::error_code ec;
        fs::create_directories(g_content / L"saves-slots", ec);
        const fs::path data = SavesDir().parent_path(), park = SlotDir(g_saveSlot), next = SlotDir(to);
        static const wchar_t* kParts[] = { L"saves", L"storage" };
        const auto moved = [&](const fs::path& fromDir, const fs::path& toDir, std::vector<const wchar_t*>* done) {
            for (const wchar_t* part : kParts)
                if (fs::exists(fromDir / part, ec))
                {
                    fs::create_directories(toDir, ec);
                    fs::rename(fromDir / part, toDir / part, ec);
                    if (ec)
                        return false;
                    if (done)
                        done->push_back(part);
                }
            return true;
        };
        const auto failed = [&] {
            g_status = T(L"The saves could not be moved (a file is in use?).", L"Les sauvegardes n'ont pas pu être déplacées (un fichier est utilisé ?).");
            return false;
        };
        if (fs::exists(park, ec))
        {
            // Never written over: an older copy left there is kept under another name.
            fs::rename(park, park.wstring() + L"-kept-" + DateText(true), ec);
            if (ec)
                return failed();
        }
        std::vector<const wchar_t*> parked;
        if (!moved(data, park, &parked))
        {
            for (const wchar_t* part : parked)
                fs::rename(park / part, data / part, ec);
            return failed();
        }
        const auto putBack = [&] {
            std::error_code e2;
            for (const wchar_t* part : parked)
                fs::rename(park / part, data / part, e2);
        };
        if (fs::exists(next, ec) && !fs::exists(next / L"saves", ec) && !fs::exists(next / L"storage", ec))
        {
            // An older Hleb's slot: the saves folder itself.
            const fs::path old = next.wstring() + L"-old";
            fs::rename(next, old, ec);
            if (ec)
            {
                putBack();
                return failed();
            }
            fs::create_directories(next, ec);
            fs::rename(old, next / L"saves", ec);
            if (ec)
            {
                std::error_code e2;
                fs::remove(next, e2);   // empty
                fs::rename(old, next, e2);
                putBack();
                return failed();
            }
            // It shared the one storage folder there was then: a copy of it goes along.
            if (fs::exists(park / L"storage", ec))
            {
                fs::copy(park / L"storage", next / L"storage", fs::copy_options::recursive, ec);
                if (ec)
                {
                    std::error_code e2;
                    fs::remove_all(next / L"storage", e2);
                    putBack();
                    return failed();
                }
            }
        }
        if (!fs::exists(next, ec))
        {
            bool made = true;
            if (to == L"100")
            {
                made = CopyFullSave(next / L"saves");
                // The 100% save's own storage folder, when it came with one.
                std::error_code e2;
                for (auto it = fs::recursive_directory_iterator(FullSaveSource(), e2); made && !e2 && it != fs::recursive_directory_iterator(); it.increment(e2))
                    if (it->is_directory(e2) && _wcsicmp(it->path().filename().c_str(), L"storage") == 0)
                    {
                        fs::copy(it->path(), next / L"storage", fs::copy_options::recursive, e2);
                        break;
                    }
            }
            else
                fs::create_directories(next / L"saves", ec);
            if (!made)
            {
                fs::remove_all(next, ec);
                putBack();
                g_status = T(L"No 100% save found: put it in Content\\saves-100.", L"Aucune sauvegarde 100 % : placez-la dans Content\\saves-100.");
                return false;
            }
        }
        std::vector<const wchar_t*> brought;
        if (!moved(next, data, &brought))
        {
            for (const wchar_t* part : brought)
                fs::rename(data / part, next / part, ec);
            putBack();
            return failed();
        }
        fs::remove(next, ec);   // empty now
        fs::create_directories(SavesDir(), ec);
        g_saveSlot = to;
        WritePrefs();
        g_hasSave = HasSave();
        LayerLog(L"save slot: " + to);
        return true;
    }
