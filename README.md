# MonDock

Un dock façon macOS pour Windows 11, en un seul petit programme (`MonDock.exe`).

Contrairement au dock de Windhawk, il ne modifie pas la barre des tâches de l'intérieur de l'Explorateur : c'est une fenêtre à part posée en bas de l'écran. Il marche donc même là où Windhawk n'arrive pas à transformer la barre, et il n'a pas besoin des droits administrateur.

## Installation

1. Copie le dossier `MonDock` où tu veux (par exemple `C:\Windhawk\MonDock`).
2. Lance `MonDock.exe`. Windows SmartScreen peut avertir que l'exe n'est pas signé : *Informations complémentaires* → *Exécuter quand même*.
3. Au premier lancement, le dock reprend les apps épinglées à ta barre des tâches.
4. Clic droit sur le dock → **Dock** → coche **Lancer au démarrage de Windows**.

## Utilisation

- **Clic** sur une app fermée : elle s'ouvre (l'icône rebondit pendant le lancement).
- **Clic** sur une app ouverte : affiche sa fenêtre. Si elle est déjà devant, la réduit. Avec plusieurs fenêtres, chaque clic passe à la suivante.
- **Clic milieu** : ouvre une nouvelle fenêtre.
- **Glisser une icône** pour changer sa place (épinglées et ouvertes). La faire passer de l'autre côté de la ligne l'épingle ou la détache. La lâcher bien au-dessus du dock (« Retirer ») la retire de ce dock. Le bouton Démarrer reste au début.
- **Clic droit** sur une app : la liste de ses fenêtres, *Nouvelle fenêtre*, *Garder dans ce dock* / *Retirer de ce dock*, *Fermer*, et le menu **Dock**.
- **Clic droit** sur le fond du dock : le menu **Dock** directement.
- Un point sous l'icône = app ouverte. Point orange + rebond = l'app demande ton attention.
- **Aperçu** : garde la souris une demi-seconde sur une app ouverte : ses fenêtres apparaissent en vignettes (en direct) au-dessus de l'icône. Clic sur une vignette = afficher cette fenêtre ; le **×** rouge (ou clic milieu) = la fermer. Windows ne donne pas d'image en direct d'une fenêtre réduite : MonDock garde donc sa dernière image (prise quand tu la quittes ou la réduis) et la montre à la place. Une fenêtre réduite avant le lancement de MonDock montre l'icône de l'app, jusqu'à ce que tu l'aies affichée une fois.
- **Pastilles** : la Corbeille affiche le nombre d'éléments ; Outlook (classique) affiche le nombre de courriels non lus de la boîte de réception.
- **Notifications** : quand un nouveau courriel arrive, ou qu'une app fait clignoter son bouton (Teams, messageries...), son icône rebondit. Si le dock était caché (fenêtre agrandie), il ressort quelques secondes pour la montrer, puis repart.
- Une ligne sépare les apps épinglées des apps ouvertes non épinglées.
- **Corbeille** (tout à droite, après une ligne, comme sur macOS) : son icône est vide ou pleine, avec une pastille du nombre d'éléments. Clic : *Ouvrir la corbeille* ou *Vider la corbeille* (avec le nombre et la taille ; Windows demande confirmation). Si tu utilises plutôt l'app [CorbeilleDock](https://github.com/Ganonduff/CorbeilleDock), décoche *Corbeille dans le dock* : CorbeilleDock reste alors toujours à droite.
- Le dock se cache tout seul devant une app en plein écran (vidéo, jeu, présentation).
- **Fenêtre agrandie** : quand une fenêtre est agrandie sur un écran, le dock de cet écran glisse sous le bord. Amène la souris tout en bas de l'écran (ou juste au-dessus de la barre Windows) pour le faire revenir ; il repart quand la souris s'éloigne. Il revient tout seul quand plus aucune fenêtre n'est agrandie.

## Plusieurs écrans

Un dock sur chaque écran, qui suit le réglage de Windows *Paramètres → Personnalisation → Barre des tâches → Comportements → « En cas d'utilisation de plusieurs affichages, afficher les applis de ma barre des tâches »* :

- **Toutes les barres des tâches** : chaque dock montre toutes les apps ouvertes.
- **Barre des tâches principale et barre de la fenêtre ouverte** : le dock principal montre tout, les autres seulement les fenêtres de leur écran.
- **Barre des tâches de la fenêtre ouverte** : chaque dock montre les fenêtres de son écran.

**Chaque écran a ses propres apps épinglées** : clic droit sur une app → *Garder dans ce dock* / *Retirer de ce dock* ne change que le dock de cet écran. Au début, un nouvel écran reçoit une copie des épinglées de l'écran principal.

Chaque dock se cache aussi indépendamment : une fenêtre agrandie sur un écran ne cache que le dock de cet écran.

Si « Afficher ma barre des tâches sur tous les écrans » est décoché dans Windows, il n'y a qu'un dock, sur l'écran principal.

## Menu « Dock »

- **Taille des icônes** : 32 à 64 px.
- **Loupe** : désactivée, 130 %, 150 %, 170 % ou 200 %.
- **Bouton Démarrer** : le logo Windows au début du dock (ouvre le menu Démarrer). Windows ouvre toujours le menu Démarrer sur l'écran principal, même depuis le dock du deuxième écran : un autre programme ne peut pas choisir l'écran.
- **Corbeille dans le dock (à droite)** et **Corbeille sur le bureau** (affiche ou cache l'icône de la corbeille sur le bureau, le même réglage que dans Windows).
- **Cacher la barre des tâches Windows** : la barre Windows disparaît (elle passe en auto-masquage et est cachée). Elle revient comme avant quand tu quittes MonDock. Attention : sans la barre, tu n'as plus la zone de notification (Wi-Fi, son, horloge) ; la touche Windows ouvre toujours le menu Démarrer.
- **Masquer quand une fenêtre est agrandie** (activé par défaut) : voir plus haut.
- **Les fenêtres agrandies s'arrêtent au-dessus du dock** : réserve la hauteur du dock, comme la barre des tâches. Seulement quand le masquage ci-dessus est désactivé.
- **Un dock sur chaque écran**.
- **Lancer au démarrage de Windows**.
- **Modifier les réglages** ouvre `MonDock.ini` dans le Bloc-notes, puis **Recharger les réglages**.

## MonDock.ini

Créé à côté de l'exe. Tu peux le copier avec le dossier sur un autre PC.

```ini
[Dock]
TailleIcones=48        ; en pixels (à 100 % d'échelle)
Loupe=170              ; en %, 100 = pas de loupe
EspaceBas=6            ; espace sous le dock, en pixels
BoutonDemarrer=1
MasquerSiAgrandie=1
TousLesEcrans=1
CacherBarreWindows=0
ReserverEspace=1
CorbeilleIntegree=1
[Epingles]
App1=C:\...\Firefox.lnk          ; un raccourci .lnk
App2=C:\Windows\notepad.exe      ; ou un .exe
App3=aumid:Microsoft.WindowsCalculator_8wekyb3d8bbwe!App   ; ou une app du Store
Nombre=3
```

`[Epingles]` est l'écran principal, `[Epingles2]` le deuxième (numérotés de gauche à droite après le principal), etc.

L'ordre se change en glissant les icônes ; tu peux aussi changer l'ordre des lignes `AppN`, puis *Recharger les réglages*. La section `[Etat]` est gérée par MonDock (ne pas modifier).

## Si quelque chose tourne mal

- Quitter le dock : clic droit → Dock → *Quitter MonDock*, ou `MonDock.exe /quitter`.
- Si MonDock s'est arrêté brutalement alors que la barre Windows était cachée : relance MonDock puis quitte-le normalement, ou redémarre l'Explorateur (Gestionnaire des tâches → Explorateur Windows → Redémarrer).

## Compiler

C++17, Win32 + GDI+, aucune dépendance. Avec le compilateur LLVM-MinGW (par exemple celui fourni avec [Windhawk](https://windhawk.net), dans `C:\Windhawk\Compiler`) :

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1
```

Un autre emplacement du compilateur : `$env:CLANG = 'C:\llvm-mingw\bin\clang++.exe'` avant de lancer `build.ps1`.

Fichiers : `main.cpp` (tout le code), `build.ps1`.

## Pas encore fait (idées pour la suite)

- Pastilles des autres apps : Windows ne laisse pas un autre programme lire les petites icônes que les apps posent sur leur bouton de la barre des tâches, ni le centre de notifications. Seules la Corbeille et Outlook (lu directement) ont une pastille.
- Se cacher aussi quand une fenêtre non agrandie (par exemple ancrée sur la moitié de l'écran) passe sur le dock.

## Licence

MIT : tu peux utiliser, modifier et partager ce code librement (voir [LICENSE](LICENSE)).
