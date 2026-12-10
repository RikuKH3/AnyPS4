#pragma once

// UI localization for the launcher (English / Japanese).
//
// settings.language follows the PS4 system language numbering that the launcher
// already passes to the game: 0 = Japanese, 1 = English.  The launcher shows
// Japanese for 0 and English for every other value.
//
// Every user-visible string in the launcher is written in English in the source
// and looked up here:
//
//   loc::Tr(L"English text")                  -> const wchar_t* (translated or original)
//   loc::TrIn(L"ctx", L"English text")        -> same, but with a context for strings
//                                                that need a different Japanese wording
//   loc::Fmt(L"Text with {0} and {1}", {a, b}) -> std::wstring with the placeholders
//                                                replaced after translation, so the
//                                                Japanese word order can differ.
//
// A string without a Japanese entry is shown in English, so a missing entry is
// never fatal.  This file is UTF-8 with a BOM so that MSVC reads the Japanese
// literals correctly even without /utf-8.

#include <atomic>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <unordered_map>

namespace loc {

inline std::atomic<bool>& JapaneseFlag() {
    static std::atomic<bool> flag{false};
    return flag;
}

// Call with settings.language whenever it is loaded or changed.
inline void SetLanguage(int language) {
    JapaneseFlag().store(language == 0);
}

inline bool IsJapanese() {
    return JapaneseFlag().load();
}

struct Entry {
    const wchar_t* english;
    const wchar_t* japanese;
};

// Language names are always shown in their own language.
// Takes a settings.language value (0 = Japanese, 1 = English).
inline const wchar_t* NativeLanguageName(int language) {
    return language == 0 ? L"日本語" : L"English";
}

inline const Entry* Entries(std::size_t& count) {
    static const Entry entries[] = {
        // ---- Window, tabs, cards -------------------------------------------------
		{L"The Witch and the Hundred Knight: Revival Edition", L"魔女と百騎兵 Revival"},
        {L"Game Launcher", L"ゲームランチャー"},
        {L"Home", L"ホーム"},
        {L"⚙  Settings", L"⚙  設定"},
        {L"Native Windows runtime.", L"Windowsネイティブランタイム。"},
        {L"Developed and tested only for this game.", L"このゲーム専用に開発・動作確認しています。"},
        {L"GAME", L"ゲーム"},
        {L"ACTIVITY", L"アクティビティ"},
        {L"PATHS AND SAVES", L"パスとセーブデータ"},
        {L"GAME AND DISCORD", L"ゲームとDiscord"},
        {L"GRAPHICS", L"グラフィック"},
        {L"SAVE SLOT", L"セーブスロット"},
        {L"AUDIO", L"サウンド"},
        {L"CONTROLS", L"操作設定"},

        // ---- Home page -------------------------------------------------------------
        {L"Ready to play.", L"プレイの準備ができています。"},
        {L"Asset files not found.", L"アセットファイルが見つかりません。"},
        {L"Ready", L"準備完了"},
        {L"Not ready", L"準備未完了"},
        {L"On Steam", L"Steamに追加済み"},
        {L"Active save slot: {0}", L"使用中：{0}"},
        {L"PLAY", L"プレイ"},
        {L"Open game folder", L"ゲームフォルダーを開く"},
        {L"Add to Steam", L"Steamに追加"},
        {L"Update Steam entry", L"Steamの登録を更新"},

        // ---- Settings page ---------------------------------------------------------
        {L"Game folder", L"ゲームフォルダー"},
        {L"Browse...", L"参照..."},
        {L"Open folder", L"フォルダーを開く"},
        {L"Export Saves", L"エクスポート"},
        {L"Import Saves", L"インポート"},
        {L"Text language", L"文字言語"},
        {L"Confirm button", L"決定ボタン"},
        {L"Cross", L"✕ボタン"},
        {L"Circle", L"○ボタン"},
        {L"Discord Rich Presence while the game runs", L"プレイ中にDiscord Rich Presenceを表示"},
        {L"Discord application id (discord.com/developers)", L"DiscordアプリID（discord.com/developers）"},
        {L"Present mode", L"表示モード"},
        {L"Frame limit", L"フレーム制限"},
        {L"Window Size (Output)", L"ウィンドウサイズ（出力）"},
        {L"1920x1080 (Default)", L"1920x1080（デフォルト）"},
        {L"2560x1600 (16:10)", L"2560x1600（16:10）"},
        {L"Scales display window. Internal game render stays 1080p.", L"表示ウィンドウのサイズを変更します。ゲーム内部の描画解像度は1080pのままです。"},
        {L"Borderless Fullscreen", L"ボーダーレスフルスクリーン"},
        {L"Unlock FPS (no frame limit, no V-Sync)", L"FPS上限を解除（V-Syncなし）"},
        {L"Persistent pipeline cache", L"パイプラインキャッシュを永続化"},
        {L"Vulkan validation layer", L"Vulkanバリデーションレイヤー"},
        {L"Headless (no rendering)", L"ヘッドレス（描画しない）"},
        {L"Diagnostics (writes logs, slows the game)", L"診断（ログ出力により動作が重くなります）"},
        {L"Slot the game loads and saves in", L"ゲームがロード／セーブに使うスロット"},
        {L"Save Slot 1 (Default)", L"セーブスロット1 (デフォルト)"},
        {L"Save Slot 2", L"セーブスロット2"},
        {L"Save Slot 3", L"セーブスロット3"},
        {L"Save Slot 4", L"セーブスロット4"},
        {L"Save Slot 5", L"セーブスロット5"},
        {L"Save Slot {0}", L"セーブスロット{0}"},
        {L"Ask which slot when saving at the fairy", L"妖精でセーブするときにスロットを選ぶ"},
        {L"Each slot has its own saves. A running game uses a new slot from its next save.", L"セーブはスロットごとに別管理です。\n起動中のゲームでは、次回のセーブから切り替わります。"},
        {L"Applied live while the game runs", L"ゲーム実行中でもすぐ反映されます。"},
        {L"Music (BGM): {0} %", L"BGM：{0}%"},
        {L"Voices and effects: {0} %", L"ボイス・効果音：{0}%"},
        {L"Music floor when the title mutes it: {0} %", L"ゲームがBGMを消した時の最低音量：{0}%"},
        {L"Click a key to change it. Escape cancels.", L"クリックして新しいキーを押します。Escでキャンセル。"},
        {L"press...", L"キー入力…"},
        {L"Use an XInput gamepad (slot 1) when connected", L"接続時はXInputゲームパッド(1台目)を使う"},
        {L"Touch pad (right side) is mapped to \"B + View button\"", L"タッチパッドボタン(右)は『B＋ビューボタン』に割り当てられています。"},

        // ---- Controller binding labels --------------------------------------------
        {L"Square", L"□ボタン"},
        {L"Triangle", L"△ボタン"},
        {L"D-pad up", L"方向キー上"},
        {L"D-pad down", L"方向キー下"},
        {L"D-pad left", L"方向キー左"},
        {L"D-pad right", L"方向キー右"},
        {L"Touch pad (left side)", L"タッチパッドボタン(左)"},
        {L"Touch pad (right side)", L"タッチパッドボタン(右)"},
        {L"Left stick up", L"左スティック上"},
        {L"Left stick down", L"左スティック下"},
        {L"Left stick left", L"左スティック左"},
        {L"Left stick right", L"左スティック右"},
        {L"Right stick up", L"右スティック上"},
        {L"Right stick down", L"右スティック下"},
        {L"Right stick left", L"右スティック左"},
        {L"Right stick right", L"右スティック右"},

        // ---- Activity log: running the game ---------------------------------------
        {L"The game saved in Save Slot {0}.", L"ゲームがセーブスロット{0}にセーブしました。"},
        {L"No executable in the install folder yet: run Install first.", L"インストールフォルダーに実行ファイルがまだありません。先にインストールを実行してください。"},
        {L"Started {0} (FPS unlocked, BGM {3} %, voices {4} %, save slot {5}, diagnostics on); log {6}", L"「{0}」を起動しました（FPS制限解除、BGM {3}%、ボイス {4}%、セーブスロット{5}、診断オン）。ログ：{6}"},
        {L"Started {0} (FPS unlocked, BGM {3} %, voices {4} %, save slot {5}); logging off", L"「{0}」を起動しました（FPS制限解除、BGM {3}%、ボイス {4}%、セーブスロット{5}）。ログ出力：オフ"},
        {L"Started {0} (present {1}, frame limit {2} fps, BGM {3} %, voices {4} %, save slot {5}, diagnostics on); log {6}", L"「{0}」を起動しました（表示モード {1}、フレーム制限 {2} fps、BGM {3}%、ボイス {4}%、セーブスロット{5}、診断オン）。ログ：{6}"},
        {L"Started {0} (present {1}, frame limit {2} fps, BGM {3} %, voices {4} %, save slot {5}); logging off", L"「{0}」を起動しました（表示モード {1}、フレーム制限 {2} fps、BGM {3}%、ボイス {4}%、セーブスロット{5}）。ログ出力：オフ"},
        {L"Could not start the title: {0}", L"ゲームを起動できませんでした：{0}"},
        {L"CreateProcess failed with code {0}", L"CreateProcessが失敗しました（コード {0}）"},
        {L"error: could not start {0}", L"エラー：{0} を起動できませんでした"},

        // ---- Discord ---------------------------------------------------------------
        {L"Discord Rich Presence is on but there is no valid application id: create one at discord.com/developers and paste it in Settings.", L"Discord Rich Presenceは有効ですが、有効なアプリケーションIDがありません。discord.com/developers で作成し、設定に貼り付けてください。"},
        {L"Discord Rich Presence: Discord is not running (no IPC pipe).", L"Discord Rich Presence：Discordが起動していません（IPCパイプがありません）。"},
        {L"Discord Rich Presence: Discord did not accept the application id; check it in Settings.", L"Discord Rich Presence：DiscordにアプリケーションIDを受け付けてもらえませんでした。設定で確認してください。"},
        {L"Discord Rich Presence: showing the game with a session timer.", L"Discord Rich Presence：経過時間つきでゲームを表示しています。"},
        {L"Playing The Witch and the Hundred Knight: Revival Edition", L"『魔女と百騎兵 Revival』をプレイ中"},

        // ---- Export / import of saves ----------------------------------------------
        {L"dialog|Export Saves", L"セーブデータのエクスポート"},
        {L"dialog|Import Saves", L"セーブデータのインポート"},
        {L"Export saves to", L"セーブデータのエクスポート先"},
        {L"Import saves from", L"セーブデータのインポート元"},
        {L"ZIP archive (*.zip)", L"ZIPアーカイブ (*.zip)"},
        {L"All files", L"すべてのファイル"},
        {L"Choose the install folder first.", L"先にインストールフォルダーを選択してください。"},
        {L"Export failed: {0}", L"エクスポートに失敗しました：{0}"},
        {L"Import failed: {0}", L"インポートに失敗しました：{0}"},
        {L"{0} files saved to {1}", L"{0}個のファイルを「{1}」に保存しました。"},
        {L"{0} files restored; the previous saves are in {1}", L"{0}個のファイルを復元しました。元のセーブデータは「{1}」に保管されています。"},
        {L"{0} files restored.", L"{0}個のファイルを復元しました。"},
        {L" The previous saves are in {0}", L"元のセーブデータは「{0}」に保管されています。"},
        {L"Close the game before importing saves.", L"セーブデータをインポートする前に、ゲームを終了してください。"},
        {L"Replace the saves in {0}\\savedata with the contents of {1}?\n\nThe current saves are kept in a savedata_backup_<date> folder next to them.", L"「{0}\\savedata」内のセーブデータを「{1}」の内容で置き換えますか？\n\n現在のセーブデータは、同じ場所の savedata_backup_<date> フォルダーに保管されます。"},
        {L"The ZIP holds no save files.", L"ZIPにセーブデータが含まれていません。"},
        {L"Cannot move the current saves aside (is the game running?): {0}", L"現在のセーブデータを退避できません（ゲームが起動中ではありませんか？）：{0}"},
        {L"Cannot put the imported saves in place.", L"インポートしたセーブデータを所定の場所に配置できません。"},

        // ---- Install ---------------------------------------------------------------
        {L"Choose the game folder (with eboot.bin) and the install folder first.", L"先にゲームフォルダー（eboot.bin があるフォルダー）とインストールフォルダーを選択してください。"},
        {L"No eboot.bin in {0}", L"{0} に eboot.bin がありません。"},
        {L"The install folder must be outside the game folder: app0 becomes a junction to the game, and the game files are never copied.", L"インストールフォルダーはゲームフォルダーの外に指定してください。app0 はゲームへのジャンクションとして作成され、ゲームファイルがコピーされることはありません。"},
        {L"Installing from the standalone package in {0}", L"スタンドアロンパッケージからインストールします：{0}"},
        {L"Installing: {0}", L"インストール中：{0}"},
        {L"Install finished: {0}", L"インストールが完了しました：{0}"},
        {L"Install failed with exit code {0}", L"インストールに失敗しました（終了コード {0}）。"},
        {L"Folder of the game (contains eboot.bin)", L"ゲームのフォルダー（eboot.bin を含む）"},
        {L"error: cannot derive a name from the game folder {0}", L"エラー：ゲームフォルダー「{0}」から名前を取得できません"},
        {L"== 1/4 relinking {0} -> {1}", L"== 1/4 再リンク中：{0} -> {1}"},
        {L"error: the relinker exited with {0}", L"エラー：リリンカーが終了コード {0} で終了しました"},
        {L"error: {0} was not written", L"エラー：{0} が書き出されませんでした"},
        {L"== 2/4 fixing the image base", L"== 2/4 イメージベースを修正中"},
        {L"error: {0}", L"エラー：{0}"},
        {L"  image base 0x%llx -> 0x%llx, %llu pointers relocated, ASLR off", L"  イメージベース 0x%llx -> 0x%llx、%llu個のポインターを再配置、ASLRオフ"},
        {L"== 3/4 copying the prebuilt libraries", L"== 3/4 ビルド済みライブラリをコピー中"},
        {L"  {0} is in use; waiting for the game to finish closing.", L"  {0} は使用中です。ゲームが完全に終了するまで待機しています。"},
        {L"error: cannot copy {0}: {1} (is the game still running?)", L"エラー：{0} をコピーできません：{1}（ゲームがまだ起動中ではありませんか？）"},
        {L"  {0} libraries copied to {1}", L"  {0}個のライブラリを「{1}」にコピーしました"},
        {L"== 4/4 laying out the install folder", L"== 4/4 インストールフォルダーを構成中"},
        {L"error: could not create the app0 junction", L"エラー：app0 のジャンクションを作成できませんでした"},
        {L"  app0 -> {0}", L"  app0 -> {0}"},
        {L"done: {0}", L"完了：{0}"},
        {L"  {0} was read-only; the attribute was removed.", L"  {0} は読み取り専用でしたが、属性を解除しました。"},
        {L"  {0} is in use by the game (process {1}). Close it; waiting up to 90 seconds for it to exit.", L"  {0} はゲーム（プロセス {1}）が使用中です。ゲームを終了してください。終了するまで最大90秒待機します。"},
        {L"error: {0} is still running. Close the game (it can take up to a minute to finish closing) and press Install again.", L"エラー：{0} がまだ実行中です。ゲームを終了してから（完全に終了するまで最大1分ほどかかることがあります）、もう一度インストールを実行してください。"},
        {L"  {0} could not be overwritten, so it was renamed to {1}; it is removed at the next Install.", L"  {0} を上書きできなかったため、{1} に名前を変更しました。次回のインストール時に削除されます。"},
        {L"error: cannot overwrite {0} (Windows error {1}). Another program has it open: close the game and anything that is using the install folder, then press Install again.", L"エラー：{0} を上書きできません（Windowsエラー {1}）。ほかのプログラムがこのファイルを開いています。ゲームやインストールフォルダーを使用中のプログラムを終了してから、もう一度インストールを実行してください。"},
        {L"error: cannot overwrite {0} (Windows error {1}). Access was denied: check that the folder is not protected (Windows controlled folder access, antivirus) and that you may write there.", L"エラー：{0} を上書きできません（Windowsエラー {1}）。アクセスが拒否されました。フォルダーが保護されていないか（Windowsのコントロールされたフォルダーアクセス、ウイルス対策ソフトなど）、書き込み権限があるかを確認してください。"},

        // ---- PE image problems (shown after "error: ") -----------------------------
        {L"cannot open {0}", L"{0} を開けません"},
        {L"not a PE file", L"PEファイルではありません"},
        {L"bad PE signature", L"PEシグネチャが不正です"},
        {L"truncated PE header", L"PEヘッダーが途中で切れています"},
        {L"not a PE32+ image", L"PE32+イメージではありません"},
        {L"truncated optional header", L"オプショナルヘッダーが途中で切れています"},
        {L"the image base must be a non-zero multiple of 64 KB", L"イメージベースは0以外の64 KBの倍数である必要があります"},
        {L"truncated section table", L"セクションテーブルが途中で切れています"},
        {L"truncated data directories", L"データディレクトリが途中で切れています"},
        {L".reloc directory outside the file", L".reloc ディレクトリがファイルの範囲外にあります"},
        {L"truncated relocation block", L"リロケーションブロックが途中で切れています"},
        {L"relocation target outside the file", L"リロケーション先がファイルの範囲外にあります"},
        {L"relocation target past the end of the file", L"リロケーション先がファイルの末尾を超えています"},
        {L"unsupported relocation type {0}", L"未対応のリロケーションタイプです：{0}"},
        {L"cannot write {0}", L"{0} に書き込めません"},
        {L"short write to {0}", L"{0} への書き込みが完了しませんでした"},

        // ---- Steam -----------------------------------------------------------------
        {L"Steam was not found: HKCU\\Software\\Valve\\Steam\\SteamPath is missing.", L"Steamが見つかりません：HKCU\\Software\\Valve\\Steam\\SteamPath がありません。"},
        {L"Steam has no userdata folder yet ({0}): sign in to Steam once and try again.", L"Steamにはまだ userdata フォルダーがありません（{0}）。一度Steamにログインしてから、もう一度お試しください。"},
        {L"No Steam account folder in {0}: sign in to Steam once and try again.", L"「{0}」にSteamアカウントのフォルダーがありません。一度Steamにログインしてから、もう一度お試しください。"},
        {L"Steam is running. Close it completely (Steam menu > Exit) and press Add to Steam again: Steam rewrites its shortcuts when it closes.", L"Steamが起動中です。Steamを完全に終了（Steamメニュー＞終了）してから、もう一度「Steamに追加」を押してください。Steamは終了時にショートカットの情報を書き換えるためです。"},
        {L"shortcuts.vdf has an unexpected layout; it was left untouched: {0}", L"shortcuts.vdf の構造が想定と異なるため、変更せずそのままにしました：{0}"},
        {L"Already on Steam.", L"すでにSteamに追加されています。"},
        {L"Could not write {0}", L"{0} に書き込めませんでした。"},
        {L"Steam shortcut updated.", L"Steamのショートカットを更新しました。"},
        {L"Added to Steam.", L"Steamに追加しました。"},
        {L"Steam artwork for app {0} in {1}:", L"Steamアートワーク（アプリID {0}、保存先 {1}）："},
        {L" Restart Steam to see \"{0}\" in your library.", L"Steamを再起動すると、ライブラリに「{0}」が表示されます。"},
        {L"vertical capsule", L"縦型カプセル"},
        {L"horizontal header", L"横型ヘッダー"},
        {L"hero banner", L"ヒーローバナー"},
        {L"logo", L"ロゴ"},
        {L"  {0}: generated from sce_sys\\pic1.png", L"  {0}：sce_sys\\pic1.png から生成しました"},
        {L"  {0}: no image found (add one to a steam_art folder)", L"  {0}：画像が見つかりません（steam_art フォルダーに追加してください）"},
        {L"  {0}: {1}", L"  {0}：{1}"},

        // ---- Save picker -----------------------------------------------------------
        {L"Save data", L"セーブデータ"},
        {L"Save Manager", L"セーブマネージャー"},
        {L"Where do you want to save your progress?\nThe other slots stay as they are.", L"ここまでの進行状況をどのスロットにセーブしますか？\nほかのスロットはそのまま残ります。"},
        {L"active", L"使用中"},
        {L"Cancel", L"キャンセル"},
        {L"Empty", L"空き"},
        {L"Saved", L"保存済み"},
        {L"Saved %d/%m/%Y %H:%M", L"保存日時：%Y/%m/%d %H:%M"},
        {L"The save was canceled.", L"セーブをキャンセルしました。"},
        {L"Saving in Save Slot {0}.", L"セーブスロット{0}にセーブしています。"},
        {L"{0} selected. The running game uses it from its next save, autosaves included.", L"{0}を選択しました。起動中のゲームでは、次回のセーブ（オートセーブを含む）から使用されます。"},
        {L"{0} selected, but the running game has not opened its save system yet: close it and press PLAY to use the new slot.", L"{0}を選択しましたが、起動中のゲームはまだセーブシステムを開いていません。新しいスロットを使うには、ゲームを終了してから「プレイ」を押してください。"},

        // ---- ZIP / backup errors ---------------------------------------------------
        {L"The folder does not exist: {0}", L"フォルダーが存在しません：{0}"},
        {L"There are no files to back up in {0}", L"「{0}」にバックアップするファイルがありません。"},
        {L"Too many files for a ZIP archive.", L"ZIPアーカイブに入れるにはファイル数が多すぎます。"},
        {L"Cannot read {0}", L"{0} を読み取れません。"},
        {L"The backup would be larger than 3.75 GB.", L"バックアップのサイズが3.75 GBを超えてしまいます。"},
        {L"Cannot write {0}", L"{0} に書き込めません。"},
        {L"Short write to {0}", L"{0} への書き込みが完了しませんでした。"},
        {L"Cannot create {0}", L"{0} を作成できません。"},
        {L"Cannot read the ZIP file {0}", L"ZIPファイルを読み取れません：{0}"},
        {L"This is not a ZIP file.", L"ZIPファイルではありません。"},
        {L"The ZIP directory is damaged.", L"ZIPのディレクトリ情報が壊れています。"},
        {L"The ZIP holds an unsafe path: {0}", L"ZIPに安全でないパスが含まれています：{0}"},
        {L"The ZIP is encrypted.", L"ZIPは暗号化されています。"},
        {L"The ZIP entry is damaged: {0}", L"ZIP内のエントリーが壊れています：{0}"},
        {L"The ZIP entry is truncated: {0}", L"ZIP内のエントリーが途中で切れています：{0}"},
        {L"Cannot decompress {0}", L"{0} を展開できません。"},
        {L"Unsupported compression method in {0}", L"{0} は未対応の圧縮方式です。"},
        {L"Checksum mismatch in {0}", L"{0} のチェックサムが一致しません。"},
    };
    count = sizeof entries / sizeof entries[0];
    return entries;
}

inline const std::unordered_map<std::wstring, const wchar_t*>& Table() {
    static const std::unordered_map<std::wstring, const wchar_t*> table = [] {
        std::unordered_map<std::wstring, const wchar_t*> map;
        std::size_t count = 0;
        const Entry* entries = Entries(count);
        for (std::size_t k = 0; k < count; ++k) map.emplace(entries[k].english, entries[k].japanese);
        return map;
    }();
    return table;
}

// Returns the Japanese text when the language is Japanese and an entry exists,
// otherwise the English text. The returned pointer stays valid for the whole run.
inline const wchar_t* Tr(const wchar_t* english) {
    if (!IsJapanese()) return english;
    const auto& table = Table();
    const auto found = table.find(english);
    return found != table.end() ? found->second : english;
}

// Same as Tr, with a context ("dialog|Export Saves" is looked up first).
inline const wchar_t* TrIn(const wchar_t* context, const wchar_t* english) {
    if (!IsJapanese()) return english;
    const auto& table = Table();
    const auto found = table.find(std::wstring(context) + L"|" + english);
    if (found != table.end()) return found->second;
    return Tr(english);
}

// Translates the template, then replaces {0}, {1}, ... with the arguments.
inline std::wstring Fmt(const wchar_t* english, std::initializer_list<std::wstring> arguments) {
    const std::wstring text = Tr(english);
    const std::wstring* values = arguments.begin();
    const std::size_t count = arguments.size();
    std::wstring out;
    out.reserve(text.size() + 32);
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'{') {
            std::size_t j = i + 1;
            std::size_t index = 0;
            while (j < text.size() && text[j] >= L'0' && text[j] <= L'9') index = index * 10 + static_cast<std::size_t>(text[j++] - L'0');
            if (j > i + 1 && j < text.size() && text[j] == L'}') {
                if (index < count) out += values[index];
                i = j;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

}  // namespace loc
