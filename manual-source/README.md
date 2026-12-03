# ROMnézia Designer QnD 1.0.1 manual source

The Python generator contains the manual's editable text and layout. The captured
images retain exactly the pixels used in the distributed PDF. Unused areas of
partially used screenshots have been blanked. Image metadata was discarded.

From the extracted source archive on Windows, install ReportLab and Pillow
and build to a new file.

    python -m pip install reportlab==4.4.9 Pillow==13.0.0
    python manual-source/build_user_manual.py ROMnezia-QnD-1.0.1-User-Manual-rebuilt.pdf

The generator reads Fraunces and Cinzel from the archive's s/assets/fonts
directory and three Segoe UI font faces from Windows. Use --fonts or
--system-fonts to point to a different directory containing the same faces.
The system fonts come from Windows. The archive does not carry copies.

The QnD build embeds the supplied release PDF. The generator is provided for
editing the manual and does not run during the software build. A fresh PDF may
have different metadata and bytes.
