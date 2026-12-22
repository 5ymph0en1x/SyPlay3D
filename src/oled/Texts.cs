using System;
using System.Globalization;

namespace SyPlay.Oled {
    // Every word the module shows, in one place, in French and in English: to add a
    // language or change a sentence, this file only. A text is asked for when it is
    // shown, so that the language can change while the window is open.
    internal static class Texts {
        public static string Language="fr";   // "fr" or "en"
        static bool Fr { get { return Language=="fr"; } }
        static string T(string fr,string en) { return Fr ? fr : en; }
        static string[] T(string[] fr,string[] en) { return Fr ? fr : en; }

        public static string Title { get { return T("Relief sur l’écran rapide","3D on the fast screen"); } }
        public static string[] Steps { get { return T(
            new[]{"Le principe","L’écran et l’horloge","Les lunettes","Le calage","Le jeu","Jouer"},
            new[]{"The principle","The screen and the clock","The glasses","The calibration","The game","Play"}); } }
        public static string Why { get { return T("Pourquoi ?","Why?"); } }
        public static string Back { get { return T("Précédent","Back"); } }
        public static string Next { get { return T("Suivant","Next"); } }
        public static string ReturnToLauncher { get { return T("←  Retour à SyPlay3D","←  Back to SyPlay3D"); } }
        // The button that changes the language names the other one, in its own words.
        public static string OtherLanguage { get { return T("English","Français"); } }
        public static string EngineRunning { get { return T("Moteur en marche","Engine running"); } }
        public static string EngineStopped { get { return T("Moteur arrêté","Engine stopped"); } }

        // 1. The principle.
        public static string PrincipleLead { get { return T(
            "Un écran ne montre qu’une image à la fois ; le relief en demande une par œil. L’idée : montrer les deux tour à tour, "+
            "si vite que chaque œil croit voir la sienne en continu, pendant que des lunettes à obturation cachent à chaque œil l’image de l’autre.",
            "A screen shows one picture at a time; 3D needs one per eye. The idea: show the two in turn, "+
            "so fast that each eye believes it sees its own all the time, while shutter glasses hide from each eye the picture meant for the other."); } }
        public static string PrincipleStrip { get { return T(
            "Un battement des lunettes dure 1/60 de seconde. L’écran, à 360 Hz, se rafraîchit six fois pendant ce temps : "+
            "deux images pour l’œil gauche, un noir, deux pour l’œil droit, un noir. Le noir laisse aux verres le temps de basculer.",
            "One beat of the glasses lasts 1/60 of a second. The screen, at 360 Hz, refreshes six times in that time: "+
            "two pictures for the left eye, one dark, two for the right eye, one dark. The dark one gives the lenses time to switch."); } }
        public static string SlowMotion { get { return T("Animation ralentie environ 200 fois.","Animation slowed down about 200 times."); } }
        public static string LeftLens { get { return T("verre gauche","left lens"); } }
        public static string RightLens { get { return T("verre droit","right lens"); } }
        public static string Open { get { return T("ouvert","open"); } }
        public static string Shut { get { return T("fermé","shut"); } }
        public static string CellLeft { get { return T("gauche","left"); } }
        public static string CellRight { get { return T("droit","right"); } }
        public static string CellDark { get { return T("noir","dark"); } }
        public static string RoleScreenTitle { get { return T("L’écran rapide","The fast screen"); } }
        public static string RoleScreen { get { return T("Montre les deux yeux en alternance, par-dessus le jeu.",
            "Shows the two eyes in turn, over the game."); } }
        public static string RoleClockTitle { get { return T("Le projecteur","The projector"); } }
        public static string RoleClock { get { return T("Ne montre rien : son signal 3D fait battre ses lunettes.",
            "Shows nothing: its 3D signal makes its glasses beat."); } }
        public static string RoleEngineTitle { get { return T("Le moteur","The engine"); } }
        public static string RoleEngine { get { return T("Fabrique les deux yeux à partir du jeu et les place au bon instant.",
            "Makes the two eyes from the game and shows each at the right instant."); } }
        public static string PrincipleWhyTitle { get { return T("Pourquoi un projecteur ?","Why a projector?"); } }
        public static string PrincipleWhy { get { return T(
            "Les lunettes ne battent que si leur émetteur reçoit un signal 3D. Le projecteur en fournit un : il sert d’horloge, rien de plus.",
            "The glasses only beat when their emitter gets a 3D signal. The projector provides one: it serves as a clock, nothing more."); } }

        // 2. The two screens.
        public static string ScreensLead { get { return T(
            "Il faut l’écran où l’on regarde le relief, et de quoi faire battre les lunettes : l’écran auquel elles appartiennent, ou un Leap Motion.",
            "You need the screen the 3D is watched on, and something to make the glasses beat: the screen they belong to, or a Leap Motion."); } }
        public static string PictureTitle { get { return T("L’écran du relief","The 3D screen"); } }
        public static string ClockTitle { get { return T("L’horloge des lunettes","The glasses' clock"); } }
        public static string Reading { get { return T("Lecture des écrans…","Reading the screens…"); } }
        public static string NoScreens { get { return T("Les écrans n’ont pas pu être lus.","The screens could not be read."); } }
        public static string Reread { get { return T("Relire les écrans","Read the screens again"); } }
        public static string Simulated { get { return T("Horloge simulée, sans lunettes","Simulated clock, without glasses"); } }
        public static string SimulatedNote { get { return T(
            "Pour voir le module tourner sans projecteur. Les lunettes ne suivent pas.",
            "To see the module run without a projector. The glasses do not follow."); } }
        public static string NoClockScreen { get { return T(
            "Aucun autre écran n’est branché : seule l’horloge simulée est possible.",
            "No other screen is plugged in: only the simulated clock is possible."); } }
        public static string ScreensWhy { get { return T(
            "Le mode de l’écran principal n’est jamais changé. Celui de l’écran des lunettes l’est pendant la séance, puis lui est rendu.",
            "The main screen's mode is never changed. The glasses' screen has its mode changed for the session, then given back."); } }
        public static string ScreenLine(Screen s) {
            return Fr ? "Écran "+s.Index+" · "+s.Width+" × "+s.Height+" à "+s.Hz+" Hz"+(s.Main ? " · principal" : "")
                      : "Screen "+s.Index+" · "+s.Width+" × "+s.Height+" at "+s.Hz+" Hz"+(s.Main ? " · main" : "");
        }
        public static string PictureVerdict(int hz) {
            int beat=Screens.PerBeat(hz);
            switch(Screens.Verdict(hz)) {
                case Level.Good: return hz+T(" Hz : six rafraîchissements par battement des lunettes. C’est la cadence essayée.",
                                             " Hz: six refreshes per beat of the glasses. This is the rate that was tried.");
                case Level.Warn: return hz+" Hz"+T(" : "+beat+" rafraîchissements par battement. Non essayé : seule la cadence de 360 Hz a été vue en relief.",
                                                   ": "+beat+" refreshes per beat. Not tried: only 360 Hz has been seen in 3D.");
                default: return hz+" Hz"+T(
                    " : trop lent. La sortie a été faite et essayée à 360 Hz, six rafraîchissements par battement des lunettes ; ici il y en aurait "+beat+".",
                    ": too slow. The output was made and tried at 360 Hz, six refreshes per beat of the glasses; here there would be "+beat+".");
            }
        }

        // The Leap Motion in the projector's place.
        public static string LeapName { get { return T("Leap Motion, sans projecteur","Leap Motion, without a projector"); } }
        public static string LeapNote { get { return T("Il envoie aux lunettes Sony leur code infrarouge, calé sur l’écran lui-même.",
            "It sends Sony glasses their infrared code, on the screen's own refreshes."); } }
        public static string LeapAbsent { get { return T("Aucun Leap Motion n’est branché.","No Leap Motion is plugged in."); } }
        public static string LeapToPrepare { get { return T(
            "Le Leap Motion est dans son état d’origine. Il faut y écrire notre programme, à refaire après chaque débranchement.",
            "The Leap Motion is as its maker made it. Our program has to be written to it, again each time it is unplugged."); } }
        public static string LeapReady { get { return T("Le Leap Motion est prêt.","The Leap Motion is ready."); } }
        public static string LeapPrepare { get { return T("Préparer le Leap Motion","Prepare the Leap Motion"); } }
        public static string LeapPreparing { get { return T("Écriture dans le Leap Motion, dix secondes environ : ne pas le débrancher.",
            "Writing to the Leap Motion, about ten seconds: do not unplug it."); } }
        public static string LeapAskFirst { get { return T("Accepte d’abord sa préparation dans la fenêtre principale.",
            "Accept its preparation in the main window first."); } }
        public static string LeapPrepareFailed(string words) { return T("Le Leap Motion n’est pas prêt : ","The Leap Motion is not ready: ")+words; }
        public static string LeapNoTool { get { return T("L’outil qui le prépare n’est pas avec ce module.",
            "The tool that prepares it is not with this module."); } }
        public static string LeapSetting { get { return T("Le Leap Motion cale les lunettes.","The Leap Motion is setting the glasses."); } }
        public static string LeapGone(string why) {
            if(why=="busy") return T("Le Leap est occupé. Ferme l’autre application.", "Leap is busy. Close the other application.");
            if(why=="unprepared") return LeapToPrepare;
            if(why=="device error") return T("Le Leap ne répond plus.", "Leap stopped responding.");
            if(why=="missing or invalid emitter.img") return T("Fichier leap/emitter.img absent ou invalide.", "Missing or invalid leap/emitter.img.");
            if(why=="no Leap Motion is plugged in") return T("Le Leap Motion n’est pas branché : image à plat jusqu’à son retour.",
                "The Leap Motion is not plugged in: flat picture until it comes back.");
            if(why.StartsWith("it runs its maker's",StringComparison.Ordinal)) return T(
                "Le Leap Motion est revenu à son état d’origine : le préparer, à l’étape «\u00A0Les lunettes\u00A0».",
                "The Leap Motion is back to its maker's state: prepare it, at the step \"The glasses\".");
            return T("Le Leap Motion ne fait pas battre les lunettes : ","The Leap Motion does not beat the glasses: ")+why;
        }
        public static string RoleLeapTitle { get { return T("Le Leap Motion","The Leap Motion"); } }
        public static string RoleLeap { get { return T("Ne filme rien : ses LED infrarouges commandent les lunettes.",
            "Films nothing: its infrared LEDs command the glasses."); } }
        public static string PrincipleWhyLeapTitle { get { return T("Pourquoi un Leap Motion ?","Why a Leap Motion?"); } }
        public static string PrincipleWhyLeap { get { return T(
            "Les lunettes n’obéissent qu’à leur code infrarouge, que leur projecteur envoie d’habitude. Le Leap Motion l’envoie à sa place.",
            "The glasses only obey their infrared code, which their projector usually sends. The Leap Motion sends it in its place."); } }
        public static string GlassesLeadLeap { get { return T(
            "Les lunettes battent sur le code infrarouge du Leap Motion. Il suit les rafraîchissements de l’écran : il n’y a plus qu’une horloge, et rien ne glisse.",
            "The glasses beat on the Leap Motion's infrared code. It follows the screen's refreshes: there is only one clock left, and nothing slides."); } }
        public static string[] GlassesListLeap { get { return T(
            new[]{"Projecteur éteint : les deux signaux se mélangeraient.",
                  "Leap Motion au pied de l’écran, vitre vers le visage.",
                  "Tête droite : l’écran et les verres sont polarisés, la séparation se dégrade tête penchée."},
            new[]{"Projector off: the two signals would mix.",
                  "Leap Motion at the foot of the screen, its glass towards your face.",
                  "Head upright: the screen and the lenses are polarised, the separation gets worse with the head tilted."}); } }
        public static string GlassesWhyLeapTitle { get { return T("Verres sombres ou verres clairs ?","Dark lenses or clear ones?"); } }
        public static string GlassesWhyLeap { get { return T(
            "Sombres, les lunettes suivent. Claires, elles ont perdu le signal : elles contrôlent le code entier et lâchent au premier manque. "+
            "Rapprocher ou tourner le Leap Motion.",
            "Dark, the glasses follow. Clear, they have lost the signal: they check the whole code and let go at the first gap. "+
            "Move the Leap Motion closer or turn it."); } }
        public static string CardWhyLeap { get { return T(
            "Les verres réagissent un peu après leur ordre, et l’image met un peu de temps à arriver : le décalage rattrape les deux. "+
            "Ce calage est gardé pour la fois suivante, à part de celui du projecteur.",
            "The lenses move a little after their order, and the picture takes a little time to arrive: the offset makes up for both. "+
            "This calibration is kept for next time, apart from the projector's."); } }

        // 3. The glasses.
        public static string GlassesLead { get { return T(
            "Les lunettes battent quand le projecteur reçoit un signal 3D. Le moteur lui envoie une image noire dans son format 3D le plus rapide : "+
            "1280 × 1470 à 60 Hz, deux images de 720 lignes l’une sur l’autre.",
            "The glasses beat when the projector gets a 3D signal. The engine sends it a black picture in its fastest 3D format: "+
            "1280 × 1470 at 60 Hz, two pictures of 720 lines one above the other."); } }
        public static string ModeThere { get { return T("Le mode 1280 × 1470 à 60 Hz existe sur cet écran.",
            "The 1280 × 1470 mode at 60 Hz exists on this screen."); } }
        public static string ModeMissing { get { return T("Le mode 1280 × 1470 à 60 Hz n’existe pas encore sur cet écran.",
            "The 1280 × 1470 mode at 60 Hz does not exist on this screen yet."); } }
        public static string ModeUnknown { get { return T(
            "Le mode 1280 × 1470 à 60 Hz n’a pas pu être cherché sur cet écran ; le moteur le dira au démarrage.",
            "The 1280 × 1470 mode at 60 Hz could not be looked for on this screen; the engine will say when it starts."); } }
        public static string ModeCreate { get { return T("Le créer au prochain démarrage","Create it at the next start"); } }
        public static string ModeWillCreate { get { return T("Il sera demandé au pilote NVIDIA au prochain démarrage.",
            "The NVIDIA driver will be asked for it at the next start."); } }
        public static string ModeSimulated { get { return T(
            "Horloge simulée : aucun écran n’est touché, et les lunettes ne suivent pas.",
            "Simulated clock: no screen is touched, and the glasses do not follow."); } }
        public static string ModeNoClock { get { return T("Choisir d’abord l’horloge des lunettes, à l’étape précédente.",
            "First choose the glasses' clock, at the previous step."); } }
        public static string[] GlassesList { get { return T(
            new[]{"Projecteur allumé, lampe comprise.",
                  "Lunettes allumées, en vue de l’émetteur du projecteur.",
                  "Tête droite : l’écran et les verres sont polarisés, la séparation se dégrade tête penchée."},
            new[]{"Projector on, lamp included.",
                  "Glasses on, in sight of the projector's emitter.",
                  "Head upright: the screen and the lenses are polarised, the separation gets worse with the head tilted."}); } }
        public static string GlassesWhyTitle { get { return T("Pourquoi 60 Hz ?","Why 60 Hz?"); } }
        public static string GlassesWhy { get { return T(
            "C’est le mode 3D le plus rapide du projecteur : chaque œil est servi 60 fois par seconde. "+
            "Avec une liaison HDMI sans fil, surveiller la chauffe en séance longue.",
            "It is the projector's fastest 3D mode: each eye is served 60 times a second. "+
            "With a wireless HDMI link, watch for heat in a long session."); } }

        // 4. The calibration.
        public static string CardLead { get { return T(
            "Un œil fermé, puis l’autre : le gauche doit voir blanc, le droit noir, sans gris ni scintillement.",
            "One eye shut, then the other: the left one must see white, the right one black, with no grey and no flicker."); } }
        public static string BeatCaption { get { return T(
            "Un battement des lunettes : six rafraîchissements de l’écran, 1/60 de seconde.",
            "One beat of the glasses: six refreshes of the screen, 1/60 of a second."); } }
        public static string LeftOpen { get { return T("verre gauche ouvert","left lens open"); } }
        public static string RightOpen { get { return T("verre droit ouvert","right lens open"); } }
        public static string OffsetLabel { get { return T("Décalage","Offset"); } }
        public static string Swap { get { return T("Inverser les yeux","Swap the eyes"); } }
        public static string ShowCard { get { return T("Afficher la mire","Show the card"); } }
        public static string HideCard { get { return T("Ranger la mire","Put the card away"); } }
        public static string LeftFirst { get { return T("œil gauche d’abord","left eye first"); } }
        public static string RightFirstText { get { return T("œil droit d’abord","right eye first"); } }
        public static string[] CardHints { get { return T(
            new[]{"Du gris, ou du blanc aux deux yeux : retoucher le décalage, pas à pas.",
                  "Noir à gauche et blanc à droite : inverser les yeux."},
            new[]{"Grey, or white for both eyes: adjust the offset, step by step.",
                  "Black on the left and white on the right: swap the eyes."}); } }
        public static string CardWhy { get { return T(
            "Les lunettes suivent le projecteur, pas l’écran. Le décalage fait tomber les images de chaque œil au milieu de l’ouverture de son verre. "+
            "Le calage est gardé pour la fois suivante ; la dérive des deux horloges, le moteur la suit tout seul.",
            "The glasses follow the projector, not the screen. The offset makes each eye's pictures fall in the middle of its lens's opening. "+
            "The calibration is kept for next time; the engine follows the drift of the two clocks by itself."); } }
        public static string CardNeedsEngine { get { return T("Les réglages agissent quand la mire ou le jeu est affiché.",
            "The settings act while the card or the game is shown."); } }

        // 5. The game.
        public static string GameLead { get { return T("Trois réglages du jeu décident de la qualité du relief.",
            "Three settings of the game decide the quality of the 3D."); } }
        public static string FixedTitle { get { return T("Fréquence fixe, pas de G-Sync","Fixed refresh, no G-Sync"); } }
        public static string FixedBody { get { return T(
            "Avec G-Sync, l’écran suit le rythme du jeu au lieu de se rafraîchir 360 fois par seconde : il ne reste plus six rafraîchissements par battement.",
            "With G-Sync, the screen follows the game's pace instead of refreshing 360 times a second: there are no longer six refreshes per beat."); } }
        public static string FixedHow { get { return T(
            "Panneau de configuration NVIDIA › Gérer les paramètres 3D › Paramètres de programme › le jeu › Technologie du moniteur : Fréquence de rafraîchissement fixe.",
            "NVIDIA Control Panel › Manage 3D settings › Program Settings › the game › Monitor Technology: Fixed Refresh."); } }
        public static string FixedState { get { return T("État lu dans le pilote : ","State read in the driver: "); } }
        public static string PaceTitle { get { return T("60 images par seconde, tenues, puis plafonnées","60 pictures a second, held, then capped"); } }
        public static string PaceBody { get { return T(
            "La sortie montre une paire d’images neuve par battement, 60 par seconde. En dessous, le mouvement saccade. "+
            "Au-dessus, la carte graphique travaille pour rien et des images de la sortie arrivent en retard. Synchronisation verticale coupée.",
            "The output shows one new pair of pictures per beat, 60 a second. Below that, the motion stutters. "+
            "Above it, the graphics card works for nothing and pictures of the output arrive late. Vertical sync off."); } }
        public static string CaptureTitle { get { return T("La capture installée dans le jeu","The capture installed in the game"); } }
        public static string CaptureBody { get { return T("Pour installer la capture, prépare le jeu depuis la fenêtre principale de SyPlay3D.",
            "Prepare the game in the main SyPlay3D window to install the capture add-on."); } }
        public static string GameLinked { get { return T("Jeu relié : ","Game linked: "); } }
        public static string GameNotLinked { get { return T("Aucun jeu relié pour l’instant.","No game linked for now."); } }
        public static string GameUnknown { get { return T("Se lit une fois le moteur démarré.","Read once the engine has started."); } }
        public static string GameNote { get { return T(
            "La génération d’images du jeu (DLSS Frame Generation) n’a pas été essayée avec cette sortie.",
            "The game's frame generation (DLSS Frame Generation) has not been tried with this output."); } }

        // 6. Play.
        public static string PlayLead { get { return T(
            "Démarrer, puis passer sur le jeu. L’image apparaît à plat pendant deux secondes, le temps de vérifier que les deux horloges tiennent ensemble, puis passe en relief.",
            "Start, then switch to the game. The picture appears flat for two seconds, the time to check that the two clocks hold together, then turns to 3D."); } }
        public static string Start { get { return T("Démarrer","Start"); } }
        public static string Stop { get { return T("Arrêter","Stop"); } }
        public static string At48 { get { return T("48 battements/s au lieu de 60","Use 48 beats/s instead of 60"); } }
        public static string Blind { get { return T("Essai A/B","Blind test"); } }
        public static string Second { get { return T("Essai B (décoché pour A)","Trial B (clear for A)"); } }
        public static string Reveal { get { return T("Révéler","Reveal"); } }
        public static string Compare { get { return T("Teste A, arrête le moteur, puis teste B.","Try A, stop the engine, then try B."); } }
        public static string Result(bool first48) { return (first48 ? "A = 48, B = 60" : "A = 60, B = 48")+T(" battements/s"," beats/s"); }
        public static string ShortLight { get { return T("Ouverture lumineuse de 1,6 rafraîchissement au lieu de 2","Light for 1.6 refreshes instead of 2"); } }
        public static string Boost { get { return T("Compenser la luminosité SDR si le HDR de Windows est actif","Boost SDR brightness when Windows HDR is on"); } }
        public static string TileState { get { return T("État","State"); } }
        public static string TilePairs { get { return T("Paires/seconde","Pairs/second"); } }
        public static string TileInTime { get { return T("Au bon moment","On time"); } }
        public static string TileScreen { get { return T("Écran","Screen"); } }
        public static string TileGlasses { get { return T("Lunettes","Glasses"); } }
        public static string StateStopped { get { return T("Arrêté","Stopped"); } }
        public static string StateStarting { get { return T("Démarrage","Starting"); } }
        public static string StateRelief { get { return T("En relief","In 3D"); } }
        public static string StateFlat { get { return T("À plat","Flat"); } }
        public static string StateWaiting { get { return T("En attente du jeu","Waiting for the game"); } }
        public static string StateCard { get { return T("Mire","Card"); } }
        public static string Dash { get { return "—"; } }
        // The two offset keys are the comma and the key to its right, whatever the keyboard:
        // the semicolon on a French one, the full stop on an English one.
        public static string Keys { get { return T(
            "Pendant le jeu, avec Ctrl+Alt : T mire · virgule et point-virgule décalage · X inverser · 0 à plat · Fin arrêter",
            "During the game, with Ctrl+Alt: T card · comma and the key to its right offset · X swap · 0 flat · End stop"); } }
        // Cut, not rounded: only every picture makes a hundred.
        public static string Share(int part,int whole) {
            if(whole<=0) return Dash;
            return (Math.Floor(1000.0*part/whole)/10).ToString("0.0",Numbers)+T("\u00A0%","%");
        }

        // What the engine's journal says, in plain words.
        public static string Starting { get { return T("Le moteur démarre.","The engine is starting."); } }
        public static string NoGame { get { return T("Aucun jeu relié. Lance un jeu déjà préparé dans SyPlay3D.",
            "No game linked. Start a game you have prepared in SyPlay3D."); } }
        public static string GameBehind { get { return T("Le jeu n’est pas au premier plan : la sortie est rangée en attendant.",
            "The game is not in front: the output is put away meanwhile."); } }
        public static string CardShown { get { return T("La mire est affichée à la place du jeu.","The card is shown in place of the game."); } }
        public static string Flat { get { return T("L’image reste à plat pendant la synchronisation des lunettes.",
            "The image stays flat while the glasses synchronize."); } }
        public static string AllGood { get { return T("Relief en place, cadence tenue.","3D in place, pace held."); } }
        public static string ClockGone { get { return T("L’écran des lunettes a disparu : image à plat jusqu’à son retour.",
            "The glasses' screen has gone: flat picture until it comes back."); } }
        public static string GSync { get { return T(
            "G-Sync est actif sur l’écran : il suit le rythme du jeu. Mettre le jeu en fréquence fixe (étape «\u00A0Le jeu\u00A0»).",
            "G-Sync is active on the screen: it follows the game's pace. Set the game to fixed refresh (step \"The game\")."); } }
        public static string Failed(string words) { return T("Le moteur a arrêté la sortie : ","The engine stopped the output: ")+words; }
        public static string Slow(double pairs) {
            return Math.Round(pairs).ToString(CultureInfo.InvariantCulture)+
                T(" paires par seconde. Le jeu reste sous la cadence des lunettes.",
                  " pairs per second. The game is running below the shutter rate.");
        }
        public static string Hitched(int hitches,int pictures) {
            return Fr ? "La présentation a ralenti "+hitches+" fois sur "+pictures+" images. Vérifie les mesures DXGI dans le journal."
                      : "Presentation slowed "+hitches+" times in "+pictures+" frames. Check DXGI timing in the log.";
        }
        public static string OffTime(int off,int seen) {
            return Fr ? "DXGI a relevé "+off+" décalages sur "+seen+" images. Essaie de limiter le jeu à la cadence des lunettes."
                      : "DXGI reported "+off+" mistimed frames out of "+seen+". Try limiting the game to the shutter rate.";
        }
        public static string Under(string window) {
            return Fr ? "Une autre fenêtre est passée devant la sortie ("+window.Replace(" of process ",", processus ")+
                        ") : elle est remise devant toutes les demi-secondes."
                      : "Another window came in front of the output ("+window.Replace(" of process ",", process ")+
                        "): it is put back in front every half second.";
        }
        public static string NoDepth(string status) {
            return Fr ? "La profondeur du jeu n’est pas prête ("+status+") : pas de relief à en tirer pour l’instant."
                      : "The game's depth is not ready ("+status+"): no 3D to draw from it for now.";
        }

        // What happens around the engine.
        public static string EngineMissing { get { return T("Moteur introuvable. Extrais toute l’archive de SyPlay3D.",
            "Engine missing. Extract the entire SyPlay3D archive."); } }
        public static string OtherEngine { get { return T(
            "Un moteur SyPlay tourne déjà, lancé ailleurs. L’arrêter d’abord : un seul peut se relier au jeu.",
            "A SyPlay engine is already running, started elsewhere. Stop it first: only one can link to the game."); } }
        public static string StillRunning { get { return T(
            "Le moteur ne s’est pas arrêté. Ctrl+Alt+Fin l’arrête ; il rend alors son mode au projecteur.",
            "The engine did not stop. Ctrl+Alt+End stops it; it then gives the projector its mode back."); } }
        public static string Stopping { get { return T("Arrêt du moteur…","Stopping the engine…"); } }
        public static string ModeNotRestored { get { return T(
            "Le mode de l’écran des lunettes n’a pas pu lui être rendu : le remettre à la main, dans les paramètres d’affichage de Windows.",
            "The glasses' screen could not be given its mode back: set it by hand, in the Windows display settings."); } }
        public static string LeftWith(int code) {
            return Fr ? "Le moteur s’est arrêté de lui-même (code "+code+"). Son journal en dit plus : captures\\engine.log."
                      : "The engine stopped by itself (code "+code+"). Its journal says more: captures\\engine.log.";
        }
        public static string EngineSaid(string words) { return T("Le moteur dit : ","The engine says: ")+words; }

        public static string Refresh(string engine) {
            if(string.IsNullOrEmpty(engine) || engine=="not known")
                return T("inconnu (le pilote ne répond pas)","unknown (the driver does not answer)");
            if(engine=="not possible") return T("impossible sur cet écran","not possible on this screen");
            if(engine.StartsWith("active",StringComparison.Ordinal)) return T("actif","active");
            return engine.Contains("the screen is in it") ? T("inactif pour l’instant, l’écran l’accepte","not active for now, the screen accepts it")
                                                          : T("inactif","not active");
        }
        // Numbers as each language writes them: 1,5 in French, 1.5 in English.
        static readonly CultureInfo French=CultureInfo.GetCultureInfo("fr-FR");
        static CultureInfo Numbers { get { return Fr ? French : CultureInfo.InvariantCulture; } }
        public static string Offset(double ms) {
            double tenth=Math.Round(ms,1);
            string digits=Math.Abs(tenth).ToString("0.0",Numbers);
            return (tenth>0 ? "+" : tenth<0 ? "−" : "")+digits+" ms";
        }
        public static string Hz(double hz) { return hz.ToString("0.00",Numbers)+" Hz"; }
    }
}
