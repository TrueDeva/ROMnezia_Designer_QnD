
"""Build the ROMnézia 1.0 English manual from verified Windows captures."""
import argparse
import os
from pathlib import Path
from PIL import Image
from reportlab.lib import colors
from reportlab.lib.utils import ImageReader
from reportlab.lib.styles import ParagraphStyle
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfgen import canvas
from reportlab.platypus import Paragraph

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("output", type=Path, help="Destination PDF")
parser.add_argument("--fonts", type=Path, default=Path(__file__).resolve().parents[1] / "s/assets/fonts",
                    help="Release font directory containing Fraunces.ttf and Cinzel.ttf")
parser.add_argument("--system-fonts", type=Path, default=Path(os.environ.get("WINDIR", "C:/Windows")) / "Fonts",
                    help="Windows fonts directory containing the Segoe UI faces")
args = parser.parse_args()
output, fonts, system_fonts = args.output, args.fonts, args.system_fonts
if output.exists():
    parser.error("Choose a destination PDF that does not already exist.")
assets = Path(__file__).resolve().with_name("captures")
screens = {p.stem: p for p in assets.glob("*.png")}
with Image.open(screens["master-seal-roadside"]) as instrument:
    if instrument.size != (1340, 940):
        raise ValueError("The instrument map requires the 1340 × 940 native Roadside capture.")
for name, path in (("Body", system_fonts / "segoeui.ttf"),
                   ("Strong", system_fonts / "segoeuib.ttf"),
                   ("Italic", system_fonts / "segoeuii.ttf"),
                   ("Title", fonts / "Fraunces.ttf"),
                   ("Inscription", fonts / "Cinzel.ttf")):
    pdfmetrics.registerFont(TTFont(name, str(path)))
pdfmetrics.registerFontFamily("Body", normal="Body", bold="Strong", italic="Italic", boldItalic="Strong")

W, H, M = 612, 792, 46
CW = W - 2*M
PAPER, INK, SOFT = "#F7F2E9", "#222626", "#515951"
GOLD, LINE, PALE = "#864322", "#D7CBB9", "#EEE4D3"
TEAL, MINT, DARK, LIGHT = "#1B605A", "#DFEBE4", "#171B1C", "#F8EEDD"
WHITE = "#FFFCF6"
c = canvas.Canvas(str(output), pagesize=(W,H), pageCompression=1)
MANUAL_EDITION = "1.0.1"
RELEASE_DATE = "4 December 2026"
c.setTitle(f"ROMnézia Designer QnD V{MANUAL_EDITION} | User manual")
c.setSubject("History, system requirements, Windows setup and the instrument interface")
c.setKeywords("ROMnézia, QnD, 1.0, MIDI, ROMpler, VST3, user manual")
page = 0

def fill(value):
    c.setFillColor(colors.HexColor(value))

def box(x,y,w,h,colour,border=None,r=0):
    fill(colour)
    if border:
        c.setStrokeColor(colors.HexColor(border))
        c.setLineWidth(.65)
    c.roundRect(x, y, w, h, r, stroke=bool(border), fill=1) if r else c.rect(x, y, w, h, stroke=bool(border), fill=1)

def rule(x1,x2,y,col=LINE):
    c.setStrokeColor(colors.HexColor(col))
    c.setLineWidth(.65)
    c.line(x1,y,x2,y)

def words(txt,x,y,face="Body",size=10,col=INK):
    fill(col)
    c.setFont(face,size)
    c.drawString(x,y,txt)

def right(txt,x,y,face="Body",size=10,col=INK):
    fill(col)
    c.setFont(face,size)
    c.drawRightString(x,y,txt)

def para(txt,x,top,width=CW,size=11,lead=None,color=INK,font="Body"):
    style=ParagraphStyle("manual", fontName=font, fontSize=size, leading=lead or size*1.41,
                         textColor=colors.HexColor(color), allowWidows=0, allowOrphans=0)
    p=Paragraph(txt, style)
    _, height=p.wrap(width, 1000)
    y=top-height
    if y<46:
        raise ValueError(f"Page {page}: text crosses footer at {y}: {txt[:55]}")
    p.drawOn(c,x,y)
    return y

def bookmark(dest,title):
    c.bookmarkPage(dest)
    c.addOutlineEntry(title,dest,level=0,closed=False)

def frame(section,dest,title,deck=None):
    global page
    page+=1
    box(0,0,W,H,PAPER)
    words("ROMNÉZIA QND",M,752,"Strong",9,GOLD)
    right(section.upper(),W-M,752,"Strong",9,TEAL)
    rule(M,W-M,740)
    bookmark(dest,title)
    end=para(title, M,719,CW,32,36,INK,"Title")
    if deck:
        end=para(deck,M,end-10,CW,11.3,15.5,SOFT)
    return end-17

def end():
    rule(M,W-M,43)
    words(f"ROMnézia QnD V{MANUAL_EDITION}  /  User manual",M,25,"Body",8,SOFT)
    right(f"{page:02d}",W-M,25,"Strong",9,GOLD)
    c.showPage()

def section(title,txt,x,top,width=CW):
    y=para(title,x,top,width,12.7,16,TEAL,"Strong")
    return para(txt,x,y-5,width,10.8,15.5)-14

def panel(title,body,x,top,width=CW,bg=PALE):
    s=ParagraphStyle("panel",fontName="Body",fontSize=10.4,leading=14.5)
    _,body_h=Paragraph(body,s).wrap(width-30,1000)
    h=body_h+50
    box(x,top-h,width,h,bg,r=6)
    box(x,top-h,3,h,TEAL if bg==MINT else GOLD)
    words(title,x+15,top-21,"Strong",11,TEAL if bg==MINT else GOLD)
    para(body,x+15,top-32,width-30,10.4,14.5)
    return top-h-15

def picture(name,x,top,width=CW,height=None,crop=None):
    img=Image.open(screens[name]).convert("RGB")
    if crop:
        img=img.crop(crop)
    height=height or width*img.height/img.width
    c.drawImage(ImageReader(img),x,top-height,width,height,mask="auto")
    c.setStrokeColor(colors.HexColor(LINE))
    c.setLineWidth(.75)
    c.rect(x,top-height,width,height,stroke=1,fill=0)
    return top-height

def caption(txt,x,top,width=CW):
    return para(txt,x,top-7,width,9,12.5,SOFT)-14

def step(n,title,body,x,top,w=CW):
    box(x,top-22,22,22,TEAL,r=4)
    words(f"{n}",x+7,top-16,"Strong",10,WHITE)
    y=para(title,x+34,top,w-34,12,16,INK,"Strong")
    return para(body,x+34,y-4,w-34,10.6,15)-15

def entry(key,body,x,top,w):
    y=para(key,x,top,w,11.1,14.3,TEAL,"Strong")
    return para(body,x,y-3,w,10.35,14.6)-12

def circle(number,x,y,r=8):
    fill("#522C20")
    c.setStrokeColor(colors.HexColor("#FFDCA8"))
    c.setLineWidth(1)
    c.circle(x,y,r,stroke=1,fill=1)
    fill(WHITE)
    c.setFont("Strong",r*1.16)
    c.drawCentredString(x,y-r*.38,str(number))

def guide_entry(n,heading,text,x,top,width):
    circle(n,x+8,top-9)
    return entry(heading,text,x+24,top,width-24)

def jump(label,x,y,w,key,dark=False):
    col=LIGHT if dark else TEAL
    words(label,x,y,"Strong",11,col)
    c.linkRect("",key,(x-3,y-4,x+w,y+13),relative=0,thickness=0)

# Cover
page += 1
bookmark("cover", "Cover")
chassis = "#17191A"
brass = "#DFB98D"
muted_ivory = "#C8BEB0"
box(0, 0, W, H, chassis)
c.radialGradient(W / 2, 551, 325,
                 [colors.HexColor(tint) for tint in ("#3B3227", "#262321", chassis)],
                 [0, .56, 1], extend=False)

c.setStrokeColor(colors.HexColor("#5C4E3D"))
c.setLineWidth(.6)
c.roundRect(23, 23, W - 46, H - 46, 10, stroke=1, fill=0)

words("USER MANUAL", M, 737, "Strong", 10, brass)
right(RELEASE_DATE, W - M, 737, "Body", 10, muted_ivory)
rule(M, W - M, 722, "#514539")

# Straight-on render of round-master-seal.blend with both chevrons hidden.
with Image.open(assets / "cover-seal.png") as seal:
    size = 180
    c.drawImage(ImageReader(seal.convert("RGBA")), (W - size) / 2, 506,
                size, size, mask="auto")

def cover_line(text, y, font, size, colour):
    fill(colour)
    c.setFont(font, size)
    c.drawCentredString(W / 2, y, text)

cover_line("ROMnézia", 422, "Title", 76, LIGHT)
cover_line("Designer QnD", 378, "Inscription", 28, brass)
cover_line(f"V{MANUAL_EDITION}", 349, "Strong", 14, brass)

rule(W / 2 - 23, W / 2 + 23, 319, "#927351")
cover_line("The MIDI cheese just grew mold.", 281, "Body", 15, LIGHT)
cover_line("Should work as unintended.", 258, "Body", 15, LIGHT)

rule(M, W - M, 190, "#514539")
words("IN THIS MANUAL", M, 167, "Strong", 9, brass)
jump("02  A brief history", M, 139, 165, "history", True)
jump("03  Setup", 231, 139, 145, "setup", True)
jump("04  System requirements", 382, 139, 182, "requirements", True)
jump("08  Audio-Warhol", M, 113, 165, "warhol", True)
jump("10  Design UI", 231, 113, 145, "design", True)
jump("17  Switch sound libraries", 382, 113, 182, "switch-library", True)
jump("18  First sounds & quick reference", M, 87, 260, "first-sounds", True)
jump("19  Sendoff", 382, 87, 182, "sendoff", True)
rule(M, W - M, 68, "#514539")
words("GEHENNA 2035", M, 44, "Strong", 9, brass)
right("Windows  /  VST3 & Standalone", W - M, 44, "Body", 9, muted_ivory)
c.showPage()

# Author's introduction and timeline
y=frame("History","history","A brief history","A note from Gergely Szalay")
y=para("Thank you for trying out <b>ROMnézia Designer QnD</b>, or QnD for short.<br/>QnD stands for <b>Quick and Dirty</b>. It will always be historically inspired, and I’ll always season it to my taste. Where my taste clashes with strict historical accuracy,<br/>that (pre)tension is part of the instrument.",M,y,CW,12,16.7)-15
y=para("I was inspecting MIDI tracks from my favourite retro games when I started noticing labels such as <b>GS, SC-88, XG, GM and GM32</b>. That sent me down a rabbit hole. I wanted to hear how the instruments in those games were supposed to sound, right down to why the same notes could feel so different on different gear.",M,y,CW,11.3,15.8)-20

y_img=picture("history-midi-inspection",M,y,253,crop=(496,0,939,274))
y_img=caption("My Amnézia MIDI inspection. The Mode column shows some of the clues I was following.",M,y_img,253)
rx=M+273
rw=CW-273
t=entry("8 August 2026  /  The playback project",
        "This is where I date the turn toward a software rack with distinct playback models for the period.",rx,y,rw)
t=entry("21 August 2026  /  A project for QnD",
        "The separate QnD project gave the playable instrument a home of its own.",rx,t,rw)
t=entry(f"{RELEASE_DATE}  /  V{MANUAL_EDITION}",
        "I can still play a simple MIDI tone. I can also stack sounds, shape their envelopes and treat them as one program.",rx,t,rw)
y=min(t,y_img)-10
y=section("The tech underneath",
    "<b>ADEL</b> stands for <b>Archival Device Emulation Layer</b>. Its API gives QnD a common way to prepare a tone and send timed MIDI events to the right playback engine. Each engine supplies the voice behaviour and the controls I’ve been able to carry through from that source.",M,y)
para("<i>Gergely Szalay  •  Gehenna 2035</i>",M,y-5,CW,10.6,15,SOFT)
end()

# Setup pages
y=frame("Setup","setup","Set up ROMnézia","Windows x64  •  VST3 and Standalone")
y=para("Open <b>ROMnezia-QnD-Setup.exe</b>. Setup installs the programs and can prepare your sound library from your own original files.",M,y,CW,11,15)-12
y=picture("start",M,y)
y=caption("The Welcome page of Setup 1.0.0. Choose the top option for a first install.",M,y)
y=step(1,"Choose what you need",
       "<b>Install ROMnézia QnD and prepare sounds</b> is the first-install route. <b>Prepare sound library</b> makes a library for an existing installation. <b>Install VST3 and Standalone</b> installs the programs and keeps the selected library. Use <b>Library Manager</b> to verify or restore a prepared library.",M,y)
step(2,"Read the license and continue",
     "On the install routes, the License page gives you the summary and access to the full terms and third-party notices. Continue to the original files page when preparing sounds.",M,y)
end()

y=frame("Setup","requirements","System requirements")
y=section("Windows and your host",
    "<b>Windows 11 x64.</b> Use the standalone app or a 64-bit DAW that hosts VST3 instruments. "
    "QnD requires the Microsoft Visual C++ x64 Redistributable, version 14.36.32532.0 or later.",M,y)
y=section("Disk space for Setup and your library",
    "The installer is about <b>120 MB</b> and extracts files to your Windows user profile. "
    "Setup checks for <b>850 MiB free</b> at the library destination when preparing all six banks. "
    "One prepared six-bank library used about <b>180 MB</b> on disk. Keep extra space for additional libraries or retained working waveforms.",M,y)
y=section("How much memory does QnD use?",
    "I left sample-loading lifecycle optimization for later. In 1.0, each instance loads the selected prepared "
    "sound banks into memory and keeps them loaded until you remove the instance or quit. "
    "The eight Program Layers share the banks within an instance.",M,y)
words("VST3 TEST CONFIGURATION",M+12,y-13,"Strong",8.5,TEAL)
right("EXTRA PRIVATE MEMORY",W-M-12,y-13,"Strong",8.5,TEAL)
y-=22
for scenario, amount in (
    ("One instance, editor closed","≈ 370 MB"),
    ("Two instances, editors closed","≈ 735 MB"),
    ("One instance, editor open","≈ 670 MB"),
):
    box(M,y-29,CW,29,WHITE,r=4)
    words(scenario,M+12,y-18,"Body",10.4)
    right(amount,W-M-12,y-18,"Strong",11,INK)
    y-=33
y=para("Measured in an isolated Windows VST3 host after a playback test with a six-bank library at "
       "48 kHz and 512 samples. Figures show private committed memory above the empty host baseline. "
       "Your DAW, library and editor can change the total.",M,y-6,CW,9.3,13,SOFT)-18
y=panel("Budget RAM for the whole project",
      "Start with <b>about 0.5 GB per loaded instance</b> and allow <b>about 0.3 GB more</b> for each editor you open. "
      "Closing the editor can leave that memory allocated. Allow separately for Windows, your DAW and other plug-ins. For large arrangements, use Program Layers "
      "where they fit, or render finished tracks to audio and remove their instances to free the library memory.",
      M,y,bg=MINT)
section("CPU and audio buffer",
    "More voices and active effects take more processing. A larger audio buffer gives the DAW more time to finish each block.",M,y-1)
end()

y=frame("Setup","sources","Find the original files","Use the required-files list before you pick a folder.")
y=picture("source-files",M+20,y,CW-40)
y=caption("Open View required files to see the Soundbank, Filename, resource links and hashes.",M+20,y,CW-40)
y=step(3,"Open View required files",
       "Use the table to identify the exact edition of each file. A hash is a fingerprint calculated from a file's contents. Setup verifies the contents by SHA-256. The table shows shortened hashes and can copy their full values.",M,y)
y=step(4,"Scan the files",
       "Keep the extracted files directly in one folder. Use <b>Scan beside Setup</b> when they are beside the installer, or choose the folder that holds them. Setup identifies matching files by contents. Resolve any missing or wrong-version files before continuing.",M,y)
panel("The sound files come from your own collection",
      "The six banks are General MIDI, 55 Series, Experimental Oboe, LA Tones, Studio Bank and 88 Series, and Virtual Bank. The Required files window includes the Windows location of <b>gm.dls</b> as a reference.",M,y)
end()

y=frame("Setup","provenance","Where the sounds came from",
        "Keep a record you can answer for when a collaborator, label or publisher asks.")
y=para("I drew the boundary at the original files. You bring the DLLs, ROMs and other inputs you have permission to use. I built QnD to help you identify the right versions and prepare them in your own library.",M,y,CW,11.6,16.6)-16
y=section("What community support covers",
    "<b>View required files</b> is the starting point. Use the filenames, hashes and linked technical references to identify the inputs. The community can help you read a scan result, trace a file mismatch and troubleshoot preparation. Keep the actual input files in your own archive and obtain them through sources you are authorised to use.",M,y)

for title,body,bg in (
    ("1  /  Where you got the originals", "Keep a source or purchase record and the applicable licence terms or permissions. Check that they cover what you intend to do, especially when submitting work for a commercial release.", PALE),
    ("2  /  Which inputs you used", "Setup's SHA-256 checks identify the exact bytes used for preparation. Save the original identification details alongside your source records.", WHITE),
    ("3  /  How you made your playable library", "Keep the exact library, its <b>library-receipt.json</b> and the matching installer. The receipt ties preparation settings and input identities to that library. Keep permissions alongside the receipt so you can answer both questions.", MINT)):
    y=panel(title,body,M,y,bg=bg)

y=section("When a track goes out",
    "If someone asks where the sounds came from, you can explain which inputs you used and how QnD made the library. Your source and permission records answer the licensing question for your intended use. Keep those notes with the music while the details are still fresh.",M,y-2)
end()

y=frame("Setup","synthesis","Make the sound library","Choose a sound method, create a seed and listen before preparing the full library.")
y=step(5,"Choose a sound method",
       "<b>Approximation</b> fits starting noise to the original sounds. <b>Audio-Warhol</b> lets you choose which parts of the fit to leave out. Choose <b>Fitted sound</b> or <b>Difference from the original (Residual)</b>. You can adjust the default <b>0.999 Fit</b> under <b>Advanced options</b> on the Sound method page.",M,y)
y=step(6,"Create starting noise and audition",
       "Press and hold <b>Hold 1 second to create noise</b>. With the button focused, you can also hold <b>Space</b> for one second. <b>Hear your generated noise</b> plays the raw seed. Setup prepares the synthesis preview automatically. Pick a <b>Preview sound</b>, then click <b>Play preview</b> for Approximation or one of the Audio-Warhol comparison buttons.",M,y)
y=picture("audio-warhol-preview",M,y,CW)
y=caption("Picked Bass with Light selected for generation.",M,y)
y=step(7,"Choose your strength and library location",
       "<b>Standard</b> is the reference. Playing <b>Light</b>, <b>Medium</b> or <b>Collapse</b> sets <b>Strength to generate</b>. You can also choose it from the dropdown. Click <b>Choose library location</b>, then <b>Review setup</b>. Confirm your choices and start preparation. In the combined route, Setup verifies the library before installing the programs.",M,y)
section("Keep an earlier library and make a fresh copy",
    "On <b>Library location</b>, open <b>Advanced options…</b> and tick "
    "<b>Prepare a fresh copy and keep earlier packages</b> to generate a separate library even when Setup finds a matching one.",M,y)
end()


y=frame("Setup","warhol","Audio-Warhol","How much can I leave out before I stop recognising the sound?")
y=para("“If I open my palm and slowly curl my fingers inwards, when does it become a fist?”",M,y,CW,11.6,16.5,INK,"Italic")
y=para("Gabriela Viorica Vlad",M,y-3,CW,10.2,14,SOFT,"Strong")-13
y=para("I wanted to ask that kind of question about sound. In Andy Warhol’s <i>Marilyn Diptych</i>, the same face comes back in repeat prints, some clear and some fading. With a piano sample, I wondered how far I could change the fit and still hear a piano. One part of the attack might be enough to give it away.",M,y,CW,11.6,16.5)-20
y=section("Start with noise and see what survives",
    "Setup starts from the noise you generated, works at four times the original sample rate and fits that noise towards the source waveform. <b>Fit</b> is a target for waveform error. Audio-Warhol changes what the fitter can use or how far it goes.",M,y)

x=M
card=(CW-2*12)/3
cardtop=y-2
for i,(title,body) in enumerate((
   ("Leave out fine detail","Skip some of the sample’s fastest changes."),
   ("Skip patches of detail","Use the seed to choose local groups of detail to leave out."),
   ("Stop fitting early","Stop partway to the target, leaving more of the starting noise."))):
    x=M+i*(card+12)
    box(x,cardtop-89,card,89,WHITE,LINE,6)
    bottom=para(title,x+11,cardtop-12,card-22,10.3,12.7,TEAL,"Strong")
    para(body,x+11,bottom-5,card-22,9.7,12.6)
y=cardtop-104
y=section("Keep the fit or keep the difference",
    "<b>Fitted sound</b> keeps the modified noise. <b>Residual</b> keeps the original waveform minus the fit. Some detail that the fit missed can come through clearly in the residual. Setup downsamples the chosen result for playback and matches its RMS level to the source. The difference can be surprisingly loud.",M,y)
y=section("What changes for you as a player",
    "The same C++ playback path for a tone handles velocity, pitch, envelopes and looping. Changing the prepared audio can give a familiar response a different texture. Setup uses the same seed and matches listening levels across strengths for each preview sound. Compare <b>Grand Piano</b>, <b>Classic Piano</b>, <b>Picked Bass</b>, <b>Snare</b>, <b>Crystal</b>, <b>Seashore</b> and <b>Helicopter</b>. Try a residual under a cleaner layer and hear which parts come through in the mix.",M,y)
para('<link href="https://www.si.edu/object/marilyn-diptych%3Anpg_T03093" color="#1B605A">Artwork reference  •  Andy Warhol, <i>Marilyn Diptych</i>, 1962</link>',M,y-2,CW,9.1,13,SOFT)
end()

y=frame("Setup","backup","Back up your library","Keep the whole library, its receipts and the installer with your music.")
y=picture("library-backup",M,y,CW,crop=(230,0,900,206))
y=caption("The backup page lists what to keep before Setup finishes.",M,y)
y=step(8,"Copy the library folder",
       "On <b>Back up your library</b>, use the copy button beside the library path. Copy the full folder, including its receipts and starting-noise record. Keep the matching Setup.exe with it.",M,y)
y=panel("A very important note for your future self",
        "Fresh preparation uses fresh starting noise. A new library can sound different. To hear an old project the same way, keep its original prepared library. Treat compatibility with future plug-in versions as uncertain and keep this installer with the receipts.",M,y,bg=MINT)
step(9,"Finish or launch Standalone",
     f"Tick <b>I’ve backed up this library</b> once the copy is safe. The final page lets you choose <b>Start Standalone</b> or finish Setup. In your DAW, add <b>ROMnezia QnD V{MANUAL_EDITION}</b> as a VST3 instrument.",M,y)
end()

# Main screen map
y=frame("Design UI","design","Find your way around","Start with a program loaded. The selected layer’s colour carries into its envelopes and effects. The red Master panels shape the whole program.")
img_top=y
img_bottom=picture("master-seal-roadside",M,y)
locations=[(424,42),(36,103),(366,103),(36,452),(36,600),(603,600),(1160,111),(36,769)]
for i,(px,py) in enumerate(locations,1):
    circle(i,M+CW*px/1340,img_top-CW*py/1340,7.8)
y=caption("Roadside Bureau 01 shown on the 1.0 instrument. The numbers identify the regions covered below.",M,img_bottom)
pairs=[
 ("Preset bar","Choose, browse and save programs.","programs"),
 ("Tone Library","Find individual sounds.","programs"),
 ("Program Layers","Build the stack and set each layer's mix.","layers"),
 ("TVA / TVF","Shape the selected layer's volume and filter.","layers"),
 ("Layer Effects","Shape one layer at a time.","effects"),
 ("Master Effects","Process the combined layer stack.","effects"),
 ("Master","Watch the meter. Click the round seal for About.","master"),
 ("Piano and wheels","Play, bend, modulate and send MIDI Panic.","master")]
for i,(head,txt,key) in enumerate(pairs):
    x=M+(i%2)*(CW/2+6)
    top=y-(i//2)*40
    guide_entry(i+1,head,txt,x,top,CW/2-9)
    c.linkRect("",key,(x,top-28,x+CW/2-10,top+2),relative=0,thickness=0)
end()

y=frame("Design UI","design-depth","How the interface is organised",
        "I wanted the controls you reach for while playing to be the ones you see first.")
y=para("I think about the instrument at four levels, from the library you prepare to the program you play. That is why a change to one tone can be local to its row, while an effect in the Master rack reaches the entire program.",M,y,CW,11.6,16.5)-22

for i,(label,body) in enumerate((
    ("Sound library","The folder Setup prepares. It holds the sounds, patch information and receipts."),
    ("Tone","A playable patch chosen in Tone Library. The bank helps you find the sound you want."),
    ("Program layer","One place to play that tone. You set the level, pan, transpose, velocity, envelopes and Layer Effects here."),
    ("Program","The saved whole: up to eight layers, four Master Effects slots and the output settings.")),1):
    y=guide_entry(i,label,body,M,y,CW)

y=panel("The 80/20 rule I aimed for",
    "I want about <b>80%</b> of the choices you make while playing on the main surface. Browse a tone, select a layer, turn an Amount knob and watch the Master. The other <b>20%</b> belongs behind the controls for when you want to go deeper.",M,y-2,bg=MINT)
y=section("Three depths you can open",
    "<b>Main surface</b> for playing and mixing. <b>Details</b> for choosing a model and editing its settings. <b>Info</b> for an individual tone’s supported controls and MIDI behaviour. This lets me keep the row readable while you play and still give you a place to investigate.",M,y)
end()

y=frame("Design UI","programs","Programs and tones","A program is the whole setup. A tone is one sound you can place in that setup.")
two=(CW-14)/2
left_bottom=picture("qnd-noritake-roadside",M,y,two,crop=(15,69,470,344))
right_bottom=picture("qnd-factory-presets",M+two+14,y,two,crop=(100,77,758,464))
left_bottom=caption("Tone Library beside the first few Program Layers.",M,left_bottom,two)
right_bottom=caption("The preset browser and its Playing note panel.",M+two+14,right_bottom,two)
y=min(left_bottom,right_bottom)-6
low1=section("Play a program",
    "Open <b>Presets</b> for Designer, Roadside Bureau or User. The browser's <b>Playing note</b> may suggest a key, a touch or a scene. Use the arrows around the preset name to step through the active bank. The arrows wrap at the ends.",M,y,254)
low2=section("Load one tone",
    "Use the Tone Library search, <b>Bank</b> and <b>Family</b> to narrow the list. Use <b>Clear text</b> in the search field to remove the query. Drag a result onto a Program Layer, then click the row to select it.",M+270,y,250)
y=min(low1,low2)-7
y=section("Save your own program",
    "Use the save icon to update an active User preset or to save a new User copy from a shipped program. Right-click it for <b>Save As…</b>. Include a custom playing note if you want to tell the next player what to try. The User browser can group presets into folders. <b>Open in Explorer</b> opens the folder on your computer.",M,y)
y=panel("Save before switching presets",
    "An asterisk means you have unsaved edits. Switching presets immediately replaces those edits. Your DAW project recalls its own program state. Use QnD's Save to update the separate <b>.qndprogram</b> file.",M,y,bg=MINT)
para("Default preset folder  •  Documents / ROMnézia / Programs",M,y,CW,10,14,SOFT)
end()

y=frame("Design UI","layers","Build a layer stack","Select the layer you want to shape. Its colour follows you into the envelope and effects panels.")
y=picture("qnd-panel-frames-layer-07",M,y,CW,crop=(16,84,1126,583))
y=caption("Layer 07 is selected. Controls marked Unverified or Unavailable depend on the loaded tone.",M,y)
y=section("Program Layer controls",
  "Set level, pan, transpose and velocity on each row. M and S mute or solo a layer. The six lenses summarize the layer's running effects and follow the current rack order. At narrow sizes the lenses stack.",M,y)
y=section("Velocity response",
  "<b>Original</b> keeps your incoming velocities. Try <b>Forte</b> for a stronger response from lighter strikes. <b>Pad 92</b> and <b>Pad 80</b> ease into lower ceilings for smoother layers. <b>Fixed 127</b> plays every strike at full velocity. Soft and Hard curves give you additional shaping.",M,y)
section("TVA and TVF",
  "<b>TVA</b> shapes the selected tone's volume attack, decay and release. <b>TVF</b> changes the tone's filter where supported, including Cutoff and Resonance. Some envelopes follow TVA and some tone controls are unavailable. Use the layer information button to see the tone's capabilities.",M,y)
end()

y=frame("Design UI","effects","Shape the sound with effects","Layer Effects follow the selected row. Master Effects process the combined signal.")
y=picture("qnd-noritake-roadside",M,y,CW,crop=(18,585,1126,744))
y=caption("Layer Effects use Amount knobs. Master Effects use faders for Mix, Return or Amount.",M,y)
y=section("Layer Effects",
 "The layer rack contains <b>Tone</b>, <b>Drive</b>, <b>Geometry</b>, <b>Echo</b>, <b>Warbler</b> and <b>Octaver</b>. Drag the cards to change their order. Use the card's settings pictogram to choose a model and edit its controls. An available, ready model can engage when you raise Amount. Use the power button to bypass it while keeping its settings.",M,y)
y=section("Master Effects",
 "Choose an effect family in any of the four slots, then open its settings. <b>EQ</b> offers the same Graphic and Parametric models as Layer Tone. A fresh Master EQ opens flat in Parametric at 100% Mix. Shape one layer with Tone, or shape the entire program with a Master EQ.",M,y)
y=section("Read the signal lights",
 "A dark lens means the effect is inactive. An idle enabled effect has a dim blue lens. The brighter colours track the signal. Red holds briefly after an overload at that effect, even when the Master output meter has headroom.",M,y)
swatches=(("Inactive","#15191A"),("Idle","#365F86"),("Quiet","#59BCFF"),("Signal","#59DF8A"),
          ("High","#FFDC66"),("Near overload","#FF9A47"),("Overload","#FF4657"))
for i,(label,col) in enumerate(swatches):
    x=M+i*CW/len(swatches)
    fill(col)
    c.setStrokeColor(colors.HexColor("#5A5045"))
    c.setLineWidth(.6)
    c.circle(x+6,y-7,5.3,fill=1,stroke=1)
    words(label,x,y-27,"Body",8.6,SOFT)
y-=48
panel("If an effect overloads",
 "Lower the signal feeding that effect. Try the relevant layer level, an earlier effect's output, or the effect's own input control. Listen again and check the same lens.",M,y,bg=MINT)
end()

y=frame("Design UI","master","The Master and performance controls","Read the output at the right. Play from the wheels and keyboard at the bottom.")
meter_w=102
meter_bottom=picture("master-seal-roadside",M,y,meter_w,crop=(1141,14,1318,899))
rx=M+meter_w+24
rw=W-M-rx
other=section("About ROMnézia",
    "Click the round seal above the Master meter to open <b>About ROMnézia</b>.",rx,y,rw)
other=section("Volume, AMP and LIM",
    "The red <b>Volume</b> fader and <b>AMP</b> set the level feeding the final limiter. New programs start with Volume at -24 dB and AMP at +24 dB. Use <b>LIM</b> to set the threshold. Listen for gain reduction on sustained peaks while setting levels.",rx,other,rw)
other=section("RMS, PK and GR",
    "<b>RMS</b> shows average output level, <b>PK</b> holds the highest sample peak and <b>GR</b> shows limiter gain reduction. Watch the left and right rails while balancing layers.",rx,other,rw)
other=section("Pitch, Mod and MIDI Panic",
    "The Pitch wheel returns to centre when released. The Mod wheel holds its position. Double-click Mod to send CC1 at zero. Use the Piano to audition and <b>MIDI Panic</b> to clear held notes and effect tails.",rx,other,rw)
other=section("Play from a controller",
    "Right-click a control for <b>MIDI Learn</b>. In <b>Settings</b>, select MiniLab MkIII, MiniLab MkII or Off under <b>Controller scheme</b>. MkIII starts selected. With a MiniLab scheme, the control takes over when it crosses the on-screen value.",rx,other,rw)
wheel_bottom=picture("qnd-noritake-roadside",rx,other,112,crop=(22,766,178,889))
caption("Pitch and Mod wheels",rx,wheel_bottom,112)
caption("About seal and Master meter",M,meter_bottom,meter_w)
end()

y=frame("Design UI","control-limits","Why controls vary by tone",
        "The controls you can use depend on the tone, its playback engine and what I’ve verified.")
y=para("I enable a control when I understand what it does in that playback path and can test the result. Sometimes the original behaviour is shared between envelopes. Sometimes it varies within the patch. Working that out takes time. Version 1.0 makes those boundaries visible on the layer you select.",M,y,CW,11.6,16.5)-18
y=picture("qnd-panel-frames-layer-07",M,y,CW,crop=(17,440,1126,583))
y=caption("A selected layer with a mixture of editable, unverified and unavailable controls.",M,y)
col=(CW-18)/2
states=(
    ("Amount","You can edit this part of the tone."),
    ("Linked to Volume / Filter","Edit the named envelope control to change the value they share."),
    ("Some tones","Only part of this patch uses the control."),
    ("Not used","The patch has no use for this control."),
    ("Unverified","I haven’t confirmed the behaviour in this playback path."),
    ("Unavailable","This playback path has no editable implementation for it in 1.0."))
for i,(label,body) in enumerate(states):
    x=M+(i%2)*(col+18)
    top=y-(i//2)*55
    entry(label,body,x,top,col)
y-=178
y=section("TVA and TVF",
    "Experimental Oboe is one example. You can edit TVA Attack and Release, and hear Cutoff and Resonance on held notes. TVA Decay and separate TVF envelope edits are unavailable. The layer’s <b>Info</b> tells you what your chosen tone supports.",M,y)
y=section("MOD, MIDI CC and MIDI Learn",
    "MOD sends <b>CC1</b>. You hear a change when the tone and its playback engine respond to CC1. The stable General MIDI route in 1.0 has no CC1 modulation response. Other incoming CCs follow the same per-engine rule. <b>MIDI Learn</b> assigns a controller to an exposed QnD control such as layer level or effect Amount, independently of the tone’s native response.",M,y)
end()

y=frame("Quick reference","switch-library","Switch sound libraries",
        "Choose a prepared library in QnD, then reload to hear it.")
y=section("Make another sound library",
    'Run the matching <b>Setup.exe</b> and choose <b>Prepare sound library</b> on Welcome. '
    'Follow <link href="#sources" color="#1B605A"><b>library preparation</b></link> on pages 5–9. '
    'Setup selects the finished library after verification. Go directly to <b>Reload QnD</b> below.',M,y)
y=step(1,"Open the library picker",
       "Click the <b>Settings</b> gear, then choose <b>Change library…</b> under <b>Sound library</b>.",M,y)
y=step(2,"Point QnD to the prepared files",
       "Choose the folder that contains your prepared libraries, or choose the specific library folder with "
       "<b>library-receipt.json</b> inside. The picker opens near your current library when it can.",M,y)
y=step(3,"Choose a library from the list",
       "In <b>Choose a prepared library</b>, select the library you want. Watch the verification percentage in the info "
       "strip. It reaches <b>100%</b> when your selection is saved. Click <b>OK</b> in the <b>Library selected</b> dialog.",M,y)

y=section("Reload QnD",
    "QnD loads the selected library when a new instance starts.",M,y-5)
col=(CW-14)/2
y=min(
    panel("Standalone","<b>Quit QnD.</b> Reopen the standalone app to load the library.",M,y,col,bg=MINT),
    panel("VST3 in a DAW","<b>Save, close, and reopen your project.</b> You can leave Cubase or your other DAW open.",
          M+col+14,y,col,bg=MINT))
y=para("Stopping playback or closing the plug-in window leaves the current QnD instance running.",
       M,y-1,CW,10.6,15,SOFT)-18

y=section("Check which library is playing",
    "After reopening, choose <b>Settings → Open media folder</b> to see the active library. "
    "A saved project recalls its patches and settings against the currently selected library. Pick the original "
    "prepared library when you want the same sound from an older project.",M,y)
section("If QnD reports a library error",
    "QnD keeps the previous selection when verification fails. Check that you picked a complete library, "
    "or use Setup’s <b>Library Manager</b> to restore a verified copy.",M,y)
end()

y=frame("Quick reference","first-sounds","Two ways to start playing","Explore. Layer or compare. Render your music early. Have fun making music and creating memories.")
col=(CW-16)/2
for i,(title,steps) in enumerate((
   ("A simple MIDI tone", "Start a new program. Drag a piano or another familiar sound from <b>Tone Library</b> into Layer 01. Keep velocity at <b>Original</b>. Play the phrase in a few registers, then save the balance if it works."),
   ("A layered pad","Start with a slow tone, then add a second tone for colour. Solo each one while balancing levels. Try <b>Pad 80</b> on the brighter layer and lengthen its TVA release if supported. Try a little Hall in <b>Master Effects</b>."))):
    x=M+(col+16)*i
    box(x,y-168,col,168,WHITE,LINE,6)
    words(title,x+14,y-28,"Strong",12,TEAL)
    para(steps,x+14,y-40,col-28,10.8,15.4)
y-=188
for head,txt in (
    ("Open a different library","For <b>Settings → Change library…</b>, see <link href=\"#switch-library\" color=\"#1B605A\"><b>Switch sound libraries</b></link> on page 17 for the picker and reload steps."),
    ("QnD opens in silence","Check the selected library. A broken or missing ledger can leave QnD open without audio. Use Setup's <b>Library Manager</b> to restore a verified copy, or prepare a fresh library."),
    ("Experimental Oboe range","Newly prepared 1.0 libraries play MIDI notes 0–127. Earlier six-zone libraries play notes 12–107."),
    ("Report a problem","Include the QnD and host versions, the preset or tone, and the shortest steps to hear or see the issue. The debug pictogram saves a local report you can review before sharing.")):
    y=entry(head,txt,M,y,CW)
rule(M,W-M,y)
para('<link href="https://github.com/TrueDeva/ROMnezia" color="#1B605A"><b>ROMnézia on GitHub</b></link>  •  Gehenna 2035  •  AGPL-3.0-only',
     M,y-10,CW,9.5,13,SOFT)
end()

# Author's sendoff
y=frame("Sendoff", "sendoff", "A note before you go")
y=para("This is an experimental instrument. The library you generate is your own. Prepare it again with fresh starting noise and you’ll get different samples. Keep your library and its receipts so you can return to the same sounds. “Which library did you use?” is now part of the bug report.",M,y,CW,12,17)-13
y=para("Some engineers cut from the same cloth as me will disagree with the whole premise. Fair enough.",M,y,CW,12,17)-18

y=para("There are no bad sounds. There are only instruments nobody’s found a use for yet. First the instrument has to fail at its intended purpose, die commercially, and be resurrected by an unintended audience. That’s when it goes from beta to <b>1.0 Release</b>.",M,y,CW,12,17)-18
y=para("You hit a home run so hard the ball goes into orbit. The umpires argue over which rule it broke. By the time the wind carries their voices away, the crowd has gone home.<br/>The ball is still up there.",M,y,CW,12,17)-25

card_height=135
box(M,y-card_height,CW,card_height,PALE,LINE,6)
words("QnD CHARACTER SHEET",M+18,y-25,"Strong",10,GOLD)
for index, stat in enumerate(("INT 20", "WIS 6", "LUCK 30")):
    words(stat,M+18+index*(CW-36)/3,y-53,"Strong",15,INK)
rule(M+18,W-M-18,y-65)
para("<b>Passive ability</b><br/>Critical Exaptation converts commercial failure into historical critical success.",
     M+18,y-76,CW-36,11,15,INK)
y-=card_height+18

box(M,y-109,CW,109,DARK,r=6)
words("CORPORATE MOTTO",M+18,y-24,"Strong",10,brass)
words("WE KNOW WHAT WE BUILT.",M+18,y-55,"Strong",18,LIGHT)
words("WE DO NOT YET KNOW WHAT IT IS.",M+18,y-82,"Strong",18,LIGHT)
end()

c.save()

