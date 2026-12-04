# ROMnézia Designer QnD player guide

## Set up on Windows

1. Keep the setup application, its matching MSI, and the included `support` and `runtime` folders together. Open **ROMnézia QnD Setup**. If Setup asks for the x64 Visual C++ runtime, use **Microsoft download**, install the runtime, then choose **Check again**.
2. Choose **Install QnD and prepare sounds** for a first install, or **Prepare sounds for installed QnD** to change the library used by your current installation.
3. On **Find your original sound files**, choose the folder containing your originals. **View required files** lists filenames and SHA-256 hashes by bank, including LA Tones. After adding or replacing a file, choose **Scan again**. Continue once all six banks are verified.
4. Choose **Approximation (Default experience)** for a result closer to the originals or **Residual (Experimental)** to hear the difference left after subtraction. Choose a fit.
5. On **Generate the starting noise**, hold **Hold to generate** or Space for one second. Use **Audition noise** to hear the first starting stream at a fixed listening level. Setup derives each sound’s starting noise from the same seed and records that seed in the receipt.
6. Confirm the library destination. The default on a first install is `%ProgramData%\Gehenna2035\ROMneziaQnD\Assets`. **Advanced options** includes **Keep working waveforms**, which uses a separate folder.
7. Review your choices and start. Setup asks for Windows administrator approval after verifying the library. Open **ROMnezia QnD** from the Start menu or load the VST3 in your DAW. Both use the prepared library shown on the final page. Reopen QnD to pick up a library change.

**Open prepared library folder** takes you to the package Setup selected. Its `library-receipt.json` records source identities and links to the sample ledgers and preparation receipts. Keep your original media in your own archive. Setup retains the control ROMs needed for the selected 55 Series and LA Tones libraries inside their respective packages.

**LA Tones** includes 128 factory programs, 30 individual rhythm sounds and the Factory Rhythm kit in a newly prepared library. Setup keeps earlier libraries available in Library Manager.

Setup selects newly generated libraries after verification and keeps the previous one. The command-line preparer accepts `--seed` if you want to repeat a seed from a receipt.

## Use an existing library

Click the **Sound Library** folder icon above QnD’s keyboard. Choose the **cache folder** that holds your prepared libraries, such as `Assets`, or choose a prepared library folder directly. Select a library from the list and reopen the DAW project after verification. A failed check leaves your previous library selected.

In Setup, open **Other options → Use a prepared library…** and select `library-receipt.json` inside a prepared library with all six banks. **Other options** also has **Install programs only** if you need to prepare sounds later.

**Library Manager…** lists previous libraries. Choose a previous library and click **Restore** to switch back. If you moved that library, use **Locate…** and open its `library-receipt.json` at the new location.

In QnD, right-click the folder icon and choose **Library Details** to check the active library. Open **Research** there for its receipt and source hashes.

Keep experimental edits in a separate copy. Playback verifies the generated assets against their sample ledgers, so editing a wave in an active package invalidates its receipt.

## Play and save

Open **Presets** and use **Designer** for **Roadside Bureau** and **Factory**, or **User** for your own programs. The browser shows programs whose sounds are available in your current library. The arrows in the name field load the previous or next preset and wrap within the active bank. An asterisk marks unsaved edits.

Use the save icon to update your User preset or name a new one. Right-click the icon or press **Shift+F10** while it is focused for **Save As…**. New presets go to **Documents/ROMnézia/Programs**. **Save elsewhere…** and **Load** work with `.qndprogram` files in other folders. The **User** bank also finds older presets saved directly in Documents.

The DAW project keeps its own edits. Use QnD’s save icon to update the separate preset file. If that file has moved or changed, save your edits as a new preset.

Drag a sound from the **Tone Library** onto a program layer. Select the layer to edit its envelope and effects. Drag a numeric value to adjust it. Right-click a control for MIDI Learn.

Open **Settings → Controller scheme** to switch between **Off**, **MiniLab MkII**, and **MiniLab MkIII**. Use Memory 1 on the MkII or the Arturia program on the MiniLab 3. The scheme controls the selected layer and uses pickup, so each hardware control takes over when it reaches the on-screen value. The DAW project remembers the scheme. Preset navigation uses its own MIDI Learn assignments.

Use **MIDI Panic** above the keyboard to clear held notes and effect tails. If an LA Tones note keeps sounding after your DAW sends All Sound Off (CC120), click **MIDI Panic**.

In Parametric EQ, the bright curve shows the combined response before Amount and dashed curves mark disabled bands. The reverb and delay plots preview how the selected model decays across frequencies.

## Set the master level

Use the red **Volume** fader or edit its number. New programs start at −24 dB with **AMP** at +24 dB. Use AMP for extra gain ahead of the limiter. **LIM** sets the limiter threshold. Scroll, drag or use the chevrons for fine changes, or click the value to type. One step above −2 dBFS selects **Off**.

The blue rails show left and right output levels. **PK** shows the held sample peak and **GR** shows how much the limiter reduces the level. Click the meter scale to clear peak history.

## Change or repair the library

If QnD opens with a missing library message, click the folder icon and choose the cache folder where the library now lives. You can right-click the same icon to open the current library folder or view **Library Details**. If every copy is missing or damaged, prepare a fresh library in Setup.

## Report a problem

Support is community-based and best effort. There is no guaranteed response time or release schedule. Include the QnD version, operating system, host and host version when applicable, the sound or preset, and the shortest steps to reproduce. The debug pictogram saves a local report you can review before sharing. A report can start with the steps alone.
