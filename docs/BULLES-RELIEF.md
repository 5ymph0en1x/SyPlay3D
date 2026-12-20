# Régulation locale du relief par surfaces

## P40 · La force suit la surface

Les bulles étaient attachées aux cellules d’une grille fixe à l’écran. Quand la vue glissait, une cellule sans correspondance exacte repartait à froid, même posée sur le même mur. Sur la partie P39, la force changeait de plus de 3 points d’une image à l’autre dans 11 % des zones à l’arrêt et dans 43 % en mouvement rapide.

1. **Grille fine.** Jusqu’à 768 cellules sur le grand côté au lieu de 192. À 2 560 × 1 440, une cellule mesure 4 pixels au lieu de 14.
2. **Héritage.** Une cellule sans prédécesseur cherche sa surface dans l’original précédent, à 7 cellules au plus (28 pixels à 2 560), avec 6 % d’écart de proximité au plus. La profondeur seule **conserve** la force. Il faut aussi une couleur proche (écart d’au plus 0,18) pour en **gagner**.
3. **Surface nouvelle.** Si aucune cellule voisine n’avait cette profondeur, la force part de zéro, comme avant.
4. **Objets fins.** Un objet plus étroit qu’une cellule est vu par la grille une image sur deux ou trois. Son absence ne prouve rien. Il prend l’ancienneté de l’image. Un pixel qu’aucune des quatre cellules voisines ne représente prend la force de la profondeur la plus proche dans un voisinage de 6 × 6 cellules.

| Pixels instables dus à la force seule | 2 px/image | 10 px/image | 22 px/image |
| --- | --- | --- | --- |
| P39 | 2,19 % | 2,48 % | 2,39 % |
| Grille fine sans héritage | 1,92 % | 2,02 % | 2,02 % |
| P40 | 0,000 % | 0,000 % | 0,005 % |

La finesse seule n’aurait presque rien changé : la recherche de correspondance porte sur ± 2 cellules, donc sur moins de pixels quand la grille s’affine.

Coût mesuré à 2 560 × 1 440 : environ 0,3 ms de carte graphique de plus par image affichée.

## P37 · Reprise du relief devant une caméra immobile

Jusqu’à la P36, une piste perdue ne pouvait revenir que si la caméra bougeait. La preuve au repos existait, mais uniquement pour une piste encore admise. La P37 l’ouvre à une piste froide dans le laboratoire B, en mode diagnostic. La banque A, les votes du validateur et le profil ne changent pas.

1. **Le capteur apprend en privé.** Les originaux non publiés passent les mêmes contrôles que la preuve P35, dans une chaîne séparée. Rien de ce qui a été appris pendant une admission n’y compte. Un refus efface la chaîne, la sonde et la réponse du moteur.
2. **Le moteur confirme une sonde de cette chaîne.** L’identité, le reçu, la ressource, la génération et l’horodatage de la réponse doivent correspondre à la sonde. La piste doit avoir été admise auparavant.
3. **Deux copies complètes voisines sont exigées.** La première reste à plat. La seconde peut être présentée avec sa propre profondeur si elle repasse tous les contrôles et si son reçu GPU est vérifié.
4. **L’autorisation expire.** Elle tombe 400 ms après la dernière réponse du moteur, ou 1 800 ms après la dernière réponse stricte. Un veto l’annule.

### Réponses du moteur

Le décalage d’échantillonnage du jeu suit un cycle de huit originaux. Sur le mur de Hellraiser, la mesure stricte réussit sur certaines phases et jamais sur d’autres, alors que l’image entière reste alignée. Exiger trois réussites d’affilée mesurait donc surtout la phase. Le canal transmet maintenant quatre réponses.

| Réponse | Condition | Effet |
| --- | --- | --- |
| Stricte | Trois mesures strictes consécutives | Ouvre la reprise en mouvement ou au repos |
| Au repos | Mesure courante stricte, au moins trois strictes parmi les huit dernières en 1 800 ms | Ouvre seulement la reprise au repos |
| Neutre | Image entière alignée sans pic net hors du coin de l’interface, ou série stricte encore incomplète | Arrête une reprise en mouvement. Prolonge une reprise au repos déjà ouverte |
| Annulation | Contradiction ou mesure inutilisable | Efface la série et toute demande |

### Présentation du dernier original vérifié

Le jeu produit plusieurs originaux pour un seul présenté. Quand le plus récent est plat, le lecteur régional prend maintenant l’original vérifié le plus récent parmi ceux terminés depuis la dernière présentation. Il doit avoir au plus 30 ms d’avance sur l’original plat. Sa couleur et sa profondeur restent ensemble. Le lecteur ne revient jamais avant une image déjà présentée. Sans lecture régionale, l’image la plus récente est toujours choisie. **Depuis la P38, cette règle ne s’applique que si l’image précédente était déjà en relief** : elle prolonge le relief sans créer d’éclairs isolés. Le choix se fait dans [BridgeConsumer::prefer_verified](../src/bridge/consumer.cpp), avec la [limite de 30 ms](../src/bridge/consumer.h).

### Lire le journal

`bubble-cold` donne l’original, la sonde confirmée et l’état : `asked` (demande reçue), `first` (première copie, à plat), `held` (copie présentable), `expired` (délai dépassé), `refused` (contrôle échoué). La ligne `Depth assist` se termine par `paced 1` quand la règle des huit mesures est satisfaite. Recouper chaque `held` avec `Regional presentation` sur le même original avant de compter du relief.

## Prédiction géométrique cyclique dans le laboratoire B

Sur une piste déjà admise, le capteur peut reconnaître la forme que devrait reprendre un secteur à la même phase du cycle d’échantillonnage. La prédiction porte sur les signatures des profondeurs. **Les deux yeux reçoivent uniquement la profondeur de l’original courant** si sa copie est vérifiée et la continuation autorisée. La banque A et les votes du validateur restent inchangés. La réacquisition d’une piste froide est décrite dans la section P37.

1. Le capteur recherche une période stable de 4 à 16 originaux. De 8 à 11 secteurs sur 12 doivent reproduire leur signature de profondeur. Les répétitions observées doivent toutes correspondre au même masque et à des multiples de la période. Une boucle complète entraîne un refus.
2. Dans les autres secteurs, chaque bulle peut explorer ses 25 points et compte une seule fois. À phase égale, il faut du changement de profondeur dans chacun de ces secteurs, au moins six bulles avec une profondeur nouvelle au total et au moins trois où profondeur et couleur changent au même point hors interface.
3. La période doit être confirmée pendant l’admission. Pour prédire un secteur à l’original `t`, sa signature doit concorder à `t − L`, `t − 2L` et `t − 3L`. Le capteur conserve la comparaison faite à `t − L` pour couvrir les périodes longues sans étendre la fenêtre de détection des répétitions de 32 originaux.
4. La prédiction peut uniquement compenser un accord inférieur à 80 % avec le plan du secteur entre deux originaux voisins. Les cinq bulles locales, les 93 % d’accord global, la référence fixe, les appuis persistants, le contrôle du recalage et les refus de copie figée restent exigés. La perte d’un reçu, une rupture de piste ou un changement de banque ou de révision imposent un nouvel apprentissage.

Chaque historique B alloue au besoin un tampon de 16 grilles de 160 × 90 points, soit environ 1,76 Mio. Un échec d’allocation bloque cette preuve. La mémoire des observations ne sert jamais de texture de secours.

### Lire le journal

Les événements `bubble-cycle` et `bubble-still` portent le numéro et le reçu de la même copie GPU. Le premier détaille les essais cycliques, les refus de phase et les recours à la prédiction. Par exemple, `28 ready 8 7ff/7ff/1 16/16` désigne l’original 28 avec une période de huit. Les trois masques hexadécimaux indiquent les secteurs répétitifs, ceux confirmés sur trois cycles et ceux où la prédiction a effectivement remplacé le test du plan. Les bits 0 à 11 parcourent la grille de gauche à droite puis de haut en bas. Les deux derniers nombres comptent les bulles nouvelles en profondeur puis les bulles nouvelles conjointement en profondeur et couleur.

| État | Interprétation |
| --- | --- |
| `learning` | La période n’est pas encore confirmée. |
| `invalid`, `loop`, `changed` | Les répétitions sont incohérentes, toute la grille se répète ou la phase attendue a changé en continuation. |
| `depth`, `colour` | Les bulles apportent trop peu de profondeur nouvelle ou trop peu de changements conjoints. |
| `memory` | L’historique dense est indisponible. |
| `ready` | La phase est recevable. Les contrôles géométriques et la publication restent à vérifier. |

Pour compter les maintiens, chercher `held` dans `bubble-still` puis vérifier la présentation du même original. Pour rejouer les contrôles ciblés depuis `build/Release`, exécuter `./sj3d_tests.exe lab_` puis `./sj3d_tests.exe lab_ --warp` en série.

## P35 · Surfaces immobiles dans le laboratoire B

La banque B ajoute une preuve de continuité pour la piste déjà admise. A garde le fonctionnement de référence. Une bascule ou une nouvelle révision exige un nouvel apprentissage. Le validateur, ses votes et ses durées ne changent pas.

Sur un plan immobile, la variation de disparité est le produit scalaire entre la pente locale et le déplacement du point d’échantillonnage. Une moitié des points de la grille sert à estimer ce déplacement en deux dimensions. L’autre moitié le vérifie dans les 576 bulles, à la fois sur deux originaux voisins et par rapport à une référence géométrique fixe. Une bulle sans preuve locale perd son ancienneté. Trois paires admises successives doivent établir un appui persistant dans les douze secteurs.

Si certains secteurs reviennent à l’identique, B exige un cycle de 4 à 16 originaux observé pendant l’admission. Le masque et la phase doivent rester identiques. Les autres secteurs doivent encore fournir une profondeur nouvelle à phase égale, avec des changements conjoints de couleur et de profondeur. Le contrôle des répétitions porte sur les 32 copies précédentes. Une boucle complète détectée, une image figée ou un secteur figé entre deux voisins ne peut pas obtenir cette preuve.

Une hypothèse d’ouverture issue de la pose mobile peut être réexaminée si les douze secteurs sont couverts, sans témoin de mouvement ni contradiction de géométrie, de couleur ou de décalage. Une surface nouvelle de 3 × 3 échantillons présentant plus de 2 % d’écart entre voisins bloque ce chemin. Le pic de couleur doit rester centré face à huit translations, avec et sans le coin inférieur droit.

Seul un original **Continue** reconfirmé peut être maintenu. La copie GPU, la génération, le lecteur régional et la piste doivent toujours être valides. Une interruption arrête la chaîne. Aucun pixel de la référence ne rejoint les yeux. Dans la P35, ce chemin ne réacquiert pas une piste froide. La P37 ajoute cette possibilité.

Dans le journal, `bubble-still` donne l’original, l’étape, le nombre de bulles persistantes, le masque d’ouverture, la période mesurée et la décision. Les étapes 1 à 5 indiquent la chaîne, le changement de scène, l’ajustement, les appuis et le recalage. Les étapes 6 à 9 correspondent à la préparation, à la disponibilité, au maintien et au contrôle de phase. Pour mesurer le résultat, recouper `held` avec `Regional presentation` sur le même original.

## P34 · Laboratoire en direct

Dans le diagnostic Hellraiser, lancer avec le capteur correspondant et sans génération d’images. La fenêtre démarre masquée. Les réglages restent en mémoire pour cette session seulement. Le mode normal ne démarre aucun laboratoire. Pour un autre banc, ajouter `--bubble-lab` à `--regional-depth --surface-memory --depth-grids`.

| Avec Ctrl + Alt | Action |
| --- | --- |
| J | Afficher ou masquer le laboratoire. Fermer la fenêtre la masque également. |
| B | Comparer A (règles P33) et B (expérience, active au démarrage). |
| K | Sélectionner la ligne suivante, en commençant par l’inertie. |
| U / I | Diminuer / augmenter la valeur d’un cran. Une modification réactive B. |
| C | Prendre le repère habituel pendant la perte ou le retour du relief. |

On peut déplacer chaque curseur à la souris. Cliquer sur la carte choisit l’une des douze zones. La dernière ligne corrige son seuil d’actualisation de −20 à +20 points sans toucher aux onze autres. Le bleu indique une mesure, le vert un seuil atteint et le jaune la zone sélectionnée. Les compteurs décrivent les mesures de la grille, y compris les propositions privées pendant une image à plat. La mention « confirmé » vient du capteur sur un original identifié. Elle ne juge pas la qualité du relief. Si le jeu masque la fenêtre, les commandes globales restent disponibles. La réinitialisation remet B aux valeurs de départ.

| Réglage B | Défaut | Effet |
| --- | ---: | --- |
| Inertie | 74 ms | Temps caractéristique de montée en puissance, avec conservation du plafond de reprise. |
| Partage | 65 % | Poids borné des voisins. Zéro coupe les propositions collectives. |
| Fusion | 6 ‰ | Erreur relative maximale de prédiction réciproque des plans. |
| Séparation | 12 ‰ | Écart des pentes admissible et coupure supplémentaire du lissage de puissance. |
| Autonomie | 35 % | Preuve propre minimale avant tout renfort. |
| Actualisation | 60 % | Confiance à atteindre pour renforcer le plan courant. |
| Puissance | 100 % | Fraction du relief réglé dans le profil, de 20 à 100 %. |

Chaque cellule suit son propre plan reprojeté, mesuré au moins deux fois de suite et synchrone. Pour une confiance personnelle p, le supplément vaut p(1−p) multiplié par le partage et par la somme des confiances propres compatibles divisée par quatre. Deux voisins directs sont nécessaires. Ce supplément reste hors de l’historique. Une cellule sans mesure ne reçoit rien. L’actualisation ne peut agir sur le rendu que si un plan déjà ancré est présent et concorde avec la profondeur courante. Chaque œil est reconstruit avec la couleur du moment.

Trois cellules qualifiées dans chacun d’au moins six secteurs répartis sur les quatre bords peuvent apporter une preuve privée. Le signal indépendant du moteur, la même source, les reçus GPU et les deux nouvelles copies intégrales restent obligatoires. Changer les réglages annule toute demande privée en cours. Les bornes de temps, les contradictions et les exclusions locales restent prioritaires.

Les paramètres transitent par snapshots numérotés entre le moteur et le capteur. Au-delà de 750 ms sans mise à jour, le capteur revient aux règles A. Les lignes `Bubble lab` du journal associent demande et application à un original. Les lignes `Bubble field` mesurent l’activité. Pour comparer, parcourir deux fois le même passage après stabilisation, avec A puis B, et ne changer qu’un paramètre à la fois. Les historiques géométriques ne sont pas effacés à la bascule.

## P33 · Les surfaces peuvent demander une nouvelle mesure

En mode diagnostic DX12, la sonde 320 × 180 tourne déjà sur un fil de travail du moteur. Après une validation sur la même piste, trois mesures consécutives doivent retrouver le pic de concordance au centre, sur toute la grille et hors du coin contrôlé. La recherche compare les décalages jusqu’à huit cellules. Une série sans vote courant peut envoyer au capteur l’identité de sa dernière mesure. Une rupture ou une réponse négative annule la demande.

Le capteur recoupe ce signal avec la dernière sonde privée de cette piste. Il exige une écriture GPU estampillée, la même ressource, la même file, la même génération et des surfaces ancrées qui concordent encore avec l’image. Les appuis communs doivent rester répartis sur au moins trois secteurs, deux lignes et deux colonnes. Une demande ne modifie aucun vote. Elle permet au capteur de tenter une copie complète avec le mécanisme de suivi existant. Les observations privées déjà en file restent privées.

La première copie complète vérifiée reste à plat. La suivante peut rendre le relief si les douze secteurs et les appuis communs passent à nouveau les contrôles. Chaque paire doit prouver son propre mouvement, y compris dans les deux sens pour le mouvement sous-pixel. Après trois confirmations ordinaires consécutives, le suivi normal peut reprendre. La voie provisoire est bornée à 100 ms et douze originaux depuis la dernière sonde confirmée. Pour renouveler ce délai, une autre sonde doit correspondre à une copie complète déjà vérifiée, porter la même ancre et réussir de nouveau le contrôle spatial du moteur. Une observation privée, un ancien message ou le seul écoulement du temps ne peuvent pas le renouveler. Un trou, un changement d’identité, une copie répétée, un veto ou un appui perdu annule la tentative. Ni la pose ni les pixels d’une ancienne paire ne sont présentés.

### Vérification dans Hellraiser

Utiliser le diagnostic avec les grilles, le suivi régional et la mémoire des surfaces actifs, génération d’images désactivée. Le journal du moteur indique `Depth bubble: candidate`. L’événement `bubble-wake` du capteur indique dans l’ordre l’original, la sonde source, les secteurs communs en hexadécimal et l’étape.

| Étape | Sens |
| --- | --- |
| 1 | Nouvelle copie demandée |
| 2 | Sonde ou appuis indisponibles, ou suivi déjà préparé |
| 3 | Première copie confirmée, encore à plat |
| 4 | Nouvelle paire confirmée pour le relief. Une sonde source plus récente indique un renouvellement |
| 5 | Tentative interrompue |
| 6 | Observation privée déjà en file |

Comparer chaque étape 4 au reçu, à `pair-output`, puis à l’original réellement présenté. Le journal de suivi seul ne mesure pas le relief perçu. Le diagnostic réserve seize fenêtres de mouvement supplémentaires aux sollicitations des bulles, dans la limite de 96 fenêtres au total. Les fenêtres restent bornées et peuvent manquer une partie de la séquence.

## P32 · Confiance locale sur une même piste

L’essai Hellraiser P31 montre deux contradictions de couleur rapprochées.
Sur 12 891, le capteur exclut le secteur 10. Sur 12 892, le secteur 6 est
à son tour contesté. La P32 peut garder les deux secteurs à plat pendant
que les surfaces restantes continuent à produire du relief.

Le capteur demande le lecteur de surfaces v4 et le mode régional D3D12.
La mémoire suit les repères ancrés que la pose courante reprojette et
que les plans tangents confirment. Elle utilise leur confiance temporelle
et le synchronisme mesuré à nouveau. Pour participer, un secteur doit
présenter trois appuis actifs. Au moins six secteurs répartis entre les
quatre bords doivent persister en commun entre deux étapes. Chaque secteur
visible doit aussi posséder les trois observations géométriques de la
mémoire régionale. Un veto réinitialise son ancienneté indépendamment
des voisins.

Le contrôle régional compare aussi séparément les deux canaux. Un secteur
structuré dont la profondeur est identique, ou texturé dont toute la couleur
reste identique, interrompt cette voie provisoire. Une ligne fraîchement
dupliquée sur une pente ou repliée vers le bord opposé peut aussi trahir
un rectangle décalé. Pour repérer aussi les répétitions en boucle, la P32
conserve les empreintes des douze secteurs de profondeur des 32 dernières
observations de la même piste. Une empreinte identique peut interdire un
maintien local. Elle ne sert jamais de preuve positive ni de source pour
les yeux. Ces contrôles conservateurs peuvent refuser un décor
immobile. Ils ne permettent pas de reconnaître toutes les copies erronées.

Une copie Map complète peut exclure un ou deux secteurs en cas de
contradiction locale de couleur. Le capteur vérifie le recalage, le sens
du mouvement et les contours sur la grille et à l’extérieur du masque.
Chaque secteur contesté reste exclu jusqu’à sa confirmation sur trois
paires successives. Le masque provisoire achète une seule nouvelle lecture
à la fois, au maximum douze étapes et 100 ms depuis son amorce. Une
observation privée ne peut pas être présentée. Une paire strictement
identique ne renouvelle pas une reprise Map provisoire. Les scènes
immobiles admises par la voie normale conservent leur traitement.

Une autre file, un autre jeton, une rupture de numérotation, une profondeur
gelée, une pose incohérente ou un reçu périmé retirent cette possibilité.
La mémoire ne contient aucun droit à présenter une ancienne texture.
Le validateur, les votes, les protections contre le retard et la détection
des gels locaux restent indépendants de cette décision.

Le canal de présentation encode le double masque avec un marqueur distinct
et les douze bits complémentaires. Un lecteur antérieur revient à plat.
Les deux yeux restent identiques dans les secteurs exclus. Le bord le
plus proche limite la disparité, puis chaque secteur retrouve sa puissance
progressivement suivant la courbe de retour existante.

### Lecture du prochain essai

- `bubble-proof` porte l’original, les masques d’appuis, de persistance et
  d’exclusion en hexadécimal, puis une étape. Les codes 2 à 5 indiquent
  respectivement la limite temporelle, la couverture, les appuis et le
  recalage. Le code 6 désigne une amorce régionale existante, 7 une
  publication partielle de la P32 et 8 une confirmation complète.
- Vérifier le reçu et l’estampille de `pair-output`, puis joindre
  `Regional presentation` et `Regional power` sur l’original exact.
  Un original non présenté ne compte pas comme un gain à 24 Hz.
- Pour chaque signalement Ctrl + Alt + C, regarder aussi les secondes
  précédentes et suivantes. Distinguer une coupure globale d’une variation
  de puissance localisée.
- Les sélections de tests `local_bubbles_` sur carte graphique et sur WARP
  couvrent le capteur, les deux masques, la projection et la sortie assemblée.

## P31 · Persistance des repères au changement de piste

Dès que la piste change, la P31 retire les autorisations de projection.
La mémoire peut toutefois conserver en privé les repères visibles, ancrés
et confirmés sur la même ressource physique. Les paramètres de vue, la file
d’écriture, l’orientation, la durée de vie et la génération doivent coïncider.
Le numéro de piste avance et l’estampille GPU doit être neuve. Le passage est
limité à douze numéros d’original et 100 ms depuis la dernière observation.
Le dernier ancrage doit dater de 220 ms au plus. Une première sonde sans
auteur confirmé peut attendre le reçu suivant sans fournir de repère.

Les repères cachés sont écartés. Les autres sont reprojetés sur les plans
mesurés, avec âge et confirmations remis à zéro. La première grille de la
nouvelle piste ne donne aucun droit de sortie. Deux paires consécutives
doivent ensuite confirmer le mouvement et le recalage couleur/profondeur.
La première peut demander une copie complète. La deuxième, sur cette copie
fraîche, doit retrouver au moins trois mêmes repères par secteur dans six
secteurs communs ou plus, répartis en haut, en bas, à gauche et à droite.
Seuls les plans mesurés sur la copie actuelle règlent le relief. Chaque
copie suivante doit refaire ses preuves jusqu’au retour du suivi normal.
Le relais ne renouvelle ni le délai initial ni les votes du validateur.

Le canal optionnel des surfaces passe en version 3. En diagnostic régional,
`landmark-proof` donne l’original, les masques hexadécimaux de support et de
liaison, puis l’étape `seed`, `private` ou `linked`. La dernière indique
une décision du capteur. Vérifier la publication du même original et de la
même piste, son estampille, sa présentation réussie et sa puissance avant
de compter une image en relief. Les essais `sj3d_tests.exe landmark_` et
`sj3d_tests.exe landmark_ --warp` contrôlent cette chaîne et ses refus.

## P30 · Continuité sélective et nouvelle piste

La combinaison du suivi régional et de la mémoire des surfaces active les deux
contrôles sur D3D12. Lancer le diagnostic avec le capteur et le moteur de la
même version. Le canal des surfaces passe à la version 2 pour empêcher un
lecteur antérieur de demander ces décisions. Le protocole des textures et
les votes du validateur restent inchangés.

**Secteur contesté.** Une seule zone sur douze peut être exclue. La copie
complète doit être demandée, vérifiée et courante. Sur un décalage isolé
ou une ouverture non confirmée, les onze autres zones doivent avoir gardé
leur historique, le modèle géométrique doit couvrir la grille, et la
concordance spatiale et temporelle doit tenir sans utiliser la zone litigieuse.
La projection existante y impose une disparité nulle pour les deux yeux.
Un désaccord géométrique, une deuxième zone en conflit, un gel ou une copie
invalide interdisent cette décision. Chaque nouvelle paire est réexaminée.
La zone doit reconstruire sa persistance avant de revenir à pleine image.

**Changement de piste.** Une nouvelle piste peut reconstruire sa preuve si
la même ressource physique a déjà été validée sur la même file, dans la
même génération et avec la même orientation. La pose et les observations de
l’ancienne piste ne sont jamais reportées. Pour le mouvement inférieur à
une cellule, des points distincts du calcul de pose comparent les erreurs
point-plan avec et sans mouvement, dans les deux sens. La couleur et les
contours de profondeur doivent aussi être synchrones. Trois paires
consécutives sur des secteurs communs et distribués permettent de demander
une nouvelle copie. Seule une quatrième vérification sur cette copie peut
produire une paire. Une observation privée reste privée.

Les lignes `spatial-proof` portent le numéro d’original puis les masques
hexadécimaux d’exclusion, de support géométrique et de réacquisition.
`partial` indique l’exclusion régionale, `reacquired` la nouvelle preuve et
`private` une observation. Vérifier la publication sur le même original puis
la présentation réussie. Ne pas déduire une durée d’affichage de ces seules
lignes. Les tests `sj3d_tests.exe spatial_` vérifient les défauts de source,
la projection et les deux vues assemblées sur carte graphique et avec
`--warp`.

## P29 · Mémoire du décor

L’option expérimentale `--regional-depth --surface-memory` active la mémoire
sur les originaux Direct3D 12. Pour une session pilotée par le lanceur, donner
à `SYPLAY_SURFACE_SESSION` et à `SYPLAY_REGIONAL_SESSION` le même nom exact
d’exécutable, extension incluse. Le scanner prédictif reste indépendant.
La génération d’images désactive cette combinaison. Enlever l’option ou la
variable de mémoire conserve le comportement régional précédent.

Le [capteur](../src/bridge/signals12.cpp) travaille après contrôle des reçus.
Le [suivi 3D](../src/core/surface_memory.cpp) maintient jusqu’à 576 repères
visibles et 576 repères occultés. Les coordonnées sont relatives à la caméra.
Une rupture entre deux originaux, un reçu manquant, un changement de piste,
de ressource, d’orientation ou de génération et un intervalle de plus de
100 ms interdisent de transporter la pose. Une caméra indéterminée redémarre
le suivi. Un plan isolé ne suffit pas pour déduire six degrés de liberté.

Le calcul estime les échelles de profondeur sur une grille 32 × 18.
Lorsqu’une bande vide sépare deux populations, le premier plan est retiré du
recalage point-plan et de sa normalisation. Il reste suivi par les appariements
bidirectionnels des bulles. La pose du décor transporte les positions et les
normales. Une surface masquée par un objet plus proche peut garder son
identité jusqu’à 220 ms. Sa puissance décroît pendant l’occultation.
Il faut retrouver une mesure compatible et deux confirmations locales avant
de faire contribuer de nouveau le repère.

Pour chaque secteur de la grille 4 × 3, le capteur compare la variation des
contours de profondeur aux variations de couleur du même intervalle et de
l’intervalle précédent. L’accord courant doit être positif et meilleur que
l’hypothèse retardée. Un bloc 4 × 4 de profondeur quasi identique suspend
cette contribution dans le secteur. Une scène immobile peut donc ne recevoir
aucune aide supplémentaire. La visibilité des deux yeux reste décidée par
la chaîne d’admission existante.

Le [canal facultatif](../src/bridge/surface_channel.h) associe au numéro
d’original et à la génération des plans tangents courants et un poids
temporel. Il ne modifie pas le protocole de partage des textures. Une
observation en avance ne sert pas au rendu de l’original courant. En cas
d’absence du paquet, le moteur conserve la régulation des bulles existante.
La [passe de réduction](../shaders/relief.hlsl) vérifie que la profondeur
actuelle appartient au plan local avant de lui attribuer le soutien mémorisé.
Ce soutien reste sous le plafond de reprise et ne réalimente pas la confiance
brute du suivi bidirectionnel. L’affichage à plat reste strict en cas de
refus. Aucun historique de couleur ou de profondeur ne remplit les yeux.

Les compteurs `Surface memory` avec la collecte active décrivent les repères
suivis, occultés, retrouvés et utilisables sur chaque original. Le compteur
`usable` mesure les candidats côté capteur. Il peut être positif sur une
sortie plate sans qu’aucune disparité ne soit envoyée aux yeux.
Les tests `sj3d_tests.exe surface_memory` et leur reprise avec `--warp`
couvrent le suivi, les ruptures et la projection. Le filtre
`addon12_landmarks` requiert une carte graphique et le jeu factice ReShade.

## P28 · Scanner prédictif

Pour l’essai sur originaux Direct3D 12, définir `SYPLAY_REGIONAL_SESSION` et
`SYPLAY_SCANNER_SESSION` avec le même nom exact d’exécutable, extension incluse.
Le moteur accepte aussi `--regional-depth --relief-scanner`. La génération
d’images désactive cette combinaison. Enlever la variable du scanner permet
de retrouver la réponse régionale P27. La mise en mémoire des grilles est
indépendante. Elle peut enregistrer des fragments de l’image du jeu.

Le scanner estime le risque que **le prochain original présenté** soit à
plat. Un second lecteur du canal de diagnostic prend les observations déjà
disponibles à chaque acquisition. Il ne bloque jamais le producteur. Seuls
les événements de la génération courante dont le numéro ne dépasse pas
l’original à rendre sont examinés. La vigilance nécessite un reçu estampillé
entre l’original précédent et l’actuel et une observation de la même piste
datant d’au plus 250 ms au moment du reçu. Une lacune efface cet indice.
Il n’intervient jamais dans la décision de publication.

Chaque prévision est figée avant le rendu et évaluée après la prochaine
présentation réussie. La première et la deuxième image de reprise, une
exclusion locale, une piste fragile et le régime établi ont des compteurs
distincts. La fréquence locale est ramenée vers la fréquence globale avec
un poids de 16 observations. Un risque excédentaire positif `x` produit la
cible `x/(0,10+x)` dans une phase fragile. Le régime établi vise zéro.
L’attaque est lissée sur 35 ms et le relâchement sur 120 ms selon l’heure
de capture. Un intervalle supérieur à 150 ms casse cette inertie. Une
répétition garde sa commande. La déconnexion efface l’apprentissage.

Pour une commande `c` entre 0 et 1, le support local `s` devient
`s × (1 − 0,30 × c × (1 − s))` avant la réduction par surface et ses
contraintes d’ordre. Après le plafond de retour, la disparité des bulles
est multipliée par `1 − 0,16 × c` pour les deux yeux. Les 16 % bornent cette
seconde composante seule. La cohérence temporelle apprise par les bulles
reste indépendante de l’atténuation. Les zones exclues restent planes.
Une profondeur manquante ou refusée ne peut jamais être rétablie ici.

Avec la collecte des grilles, rapprocher les lignes `Relief forecast`,
`Regional presentation` et `Regional power` par numéro d’original. Les
phases 0 à 4 représentent dans l’ordre le régime établi, le premier
retour, le deuxième retour, l’exclusion locale et la vigilance. Une
commande résiduelle en relâchement ne constitue pas une nouvelle alerte.
La perte ouverte à la fermeture est à isoler dans les comparaisons.

## Mode de base

Le moteur de développement dispose de l’option `--relief-bubbles`. Elle s’applique aux images originales admises par le pont, sans aucune modification du profil. Le mode historique reste le réglage par défaut. Le comparateur à point fixe et la génération d’images du moteur conservent leur chemin habituel. Le capteur, le protocole et le validateur restent indépendants de cette option.

## Traiter un original

Le [moteur](../src/apps/engine.cpp) transmet l’identifiant d’original, le temps de présentation du jeu en millisecondes et le type de source couleur au [rendu](../src/relief/relief.cpp). Il effectue la séparation de l’interface et l’orientation de la carte avant le suivi. L’historique des bulles est distinct de la convergence automatique.

Les [passes de calcul](../shaders/relief.hlsl) restent sur le GPU. Leur grille ne dépasse pas 768 cellules sur le grand côté (192 jusqu’à la P39). À 1 920 × 1 080, le pas vaut 3 pixels de couleur. La conversion vers les coordonnées de profondeur tient compte des mises à l’échelle.

1. `CS_BubbleSample` relève la proximité inversée et la couleur au centre de chaque cellule. Une zone tenue par le joueur, une proximité nulle ou une valeur non finie ne peuvent servir d’appui.
2. `CS_BubbleMatch` recherche un décalage d’au plus deux cellules par axe entre les deux originaux. La géométrie, la couleur et le voisinage interviennent dans les deux sens. Une translation ambiguë ne peut reprendre l’ancien appui. Une cellule identique peut rester sur place.
3. `CS_BubbleTrack` vérifie le retour au point de départ. Le seul scalaire transmis à l’original suivant est l’appui temporel. Une correspondance réciproque porte sa valeur de c à 1 − (1 − c) exp(−Δt / 95 ms). Une cellule sans correspondance hérite de sa surface si elle était déjà là (P40), sinon elle démarre à zéro. L’indice du prédécesseur sert au diagnostic.
4. `CS_BubbleRows` combine les quatre voisins directs dont la pente est compatible. Le noyau compact pondère un voisin à une cellule de distance par (1 − 1/4)³. Seul l’excédent d’appui du voisin contribue à la fusion. Une moyenne par segment horizontal puis vertical dans `CS_BubbleColumns` distribue la commande sur la surface. Les ruptures interrompent les segments. L’appui fusionné ne réalimente jamais la mémoire.
5. `CS_Disparity` interpole l’appui sur les cellules proches de la géométrie du pixel. Après la compression habituelle, la puissance varie de 45 % à 100 % selon l’appui. Pour un point devant l’écran, une compression supplémentaire divise son décalage d par 1 + 0,28 d / limite avant. La fonction est croissante. L’encadrement puis la reconstruction des deux yeux utilisent une seule disparité signée.

### Ordre des plans

Si une surface se dévoile devant un plan déjà stable, sa puissance réduite peut inverser l’ordre des plans. Pour deux décalages de même signe, de modules D > B après compression, la commande réserve au moins 0,45 (D − B) d’écart face au décalage maximal accessible au voisin de module B. Le plafond commun dépend du temps depuis la reprise. La borne est propagée le long des segments de grille. Elle protège les frontières échantillonnées. Les contours plus fins que la grille et les surfaces non résolues demandent encore une vérification visuelle.

### Ruptures

Une répétition du même original ne fait pas progresser l’appui. Une coupure, la désactivation, une modification de résolution ou d’orientation, une autre origine couleur, un identifiant ou un temps non croissant sur un nouvel original, ou un écart de plus de 150 ms interrompent la transmission de confiance. La géométrie utilisée par les yeux provient toujours de la carte courante. Sur une image déclarée plate, les deux yeux reçoivent la couleur courante et la disparité est annulée. La régulation ne crée aucun droit de publier une paire refusée.

## Expérience régionale de la P27

L’option `--regional-depth` active les bulles et la validation régionale sur les originaux. Le lanceur de développement la réserve au nom d’exécutable exact indiqué par `SYPLAY_REGIONAL_SESSION`, hors démonstration et génération d’images. Le mode historique, les profils et le comportement de `--relief-bubbles` seul restent inchangés. Pour la campagne instrumentée, `SYPLAY_GRID_SESSION` désigne le même exécutable. En ligne de commande, `--depth-grids` active cet enregistrement.

### Viscosité et puissance

En cas de correspondance réciproque, l’appui brut évolue selon `u ← u + (1 − u) × (1 − exp(−Δt / τ))`. La P26 applique directement cet appui avec τ = 95 ms. En P27, τ = 74 ms et la fusion spatiale reçoit `u × (0,20 + 0,80 × u)`. Sur un plan uniforme sans autre contrainte, la puissance relative vaut donc `0,45 + 0,55 × u × (0,20 + 0,80 × u)`. Le moteur conserve l’appui brut pour le prochain original. La première image valide conserve sa puissance initiale. Un retour isolé sur une seule image reste visible.

### Admission et limites de la confiance

1. Sur le chemin Direct3D 12 à files distinctes, le [producteur](../src/bridge/producer12.cpp) garde si possible une copie privée de la carte courante, y compris en observation. Le plafond de 96 Mio par copie reste en vigueur. En cas d’échec en observation, la sonde réduite reste disponible sans droit de rendu. Le reçu GPU et la fin des écritures sont vérifiés avant publication.
2. Le [suivi](../src/core/depth_signals.cpp) réserve une exception locale à une carte déjà suivie et à l’endroit. Il exige la même source, des originaux voisins, un reçu croissant, une géométrie couvrant les douze zones, onze zones persistantes, au moins trois témoins, un recalage et un mouvement synchrones. Une contradiction de couleur unique peut alors écarter la zone concernée. Toute contradiction géométrique ou tout décalage exclut cette exception. Les observations privées ne valident aucune surface à elles seules.
3. L’original suivant doit apporter une **nouvelle** carte et ses propres preuves. Le masque peut couvrir aussi cet original si les onze autres zones sont à nouveau démontrées. La réadmission complète suit les vérifications ordinaires. Aucun ancien pixel de profondeur ne sert à combler la transition.
4. Le [protocole](../src/bridge/protocol.h) utilise un masque à un seul bit et son complément. L’autorisation est liée à la génération du consommateur. Un lecteur non activé traite une paire partielle comme plate. Dans la zone exclue, le rendu annule la disparité et le suivi local. Un raccord progressif protège le bord extérieur dans les deux yeux.
5. Au retour, le moteur sépare temporairement la moyenne spatiale de la zone concernée et plafonne sa remontée selon la même courbe. Le plafond se raccorde au bord voisin et disparaît après huit constantes de temps, quand l’écart théorique est inférieur à 0,034 point. Seuls des temps de retour sont conservés à cet effet. La couleur d’origine sert de référence stable pour le suivi du HUD intégré. Les corrections susceptibles de déplacer une zone exclue sont suspendues sur la paire partielle.

### Observations du prochain essai

Les archives `.sjmotion` réservent jusqu’à 32 fenêtres supplémentaires aux changements de décision de suivi. Une fenêtre contient jusqu’à quatre originaux précédents, l’original visé et son successeur. Un trou ou un changement de source interrompt la fenêtre. La saturation des quotas, du canal ou des quatre lectures asynchrones peut laisser des mesures absentes.

- `pair-output` fournit la disposition, le reçu, la présence de la copie et le masque. Utiliser l’original du **reçu** et son estampille, car la ligne peut être émise plus tard.
- `Regional presentation` enregistre le résultat de présentation et le masque par original. Un retour réussi de l’API ne prouve pas ce qui a été perçu à l’écran.
- `Regional power` donne douze triplets dans l’ordre des lignes. Chaque triplet contient le nombre de points sondés et les sommes des disparités absolues avant et après régulation, en 1/64 de pixel, à raison d’un point par carré de 16 pixels de côté. Le compteur nul et une ligne manquante doivent rester des données indisponibles.
- Le banc `sj3d_tests.exe regional` vérifie la chaîne, les masques, la reprise et les défauts de profondeur. Refaire la sélection avec `--warp`. Les scènes à 24 Hz ont une horloge simulée.

## Vérification

Compiler les cibles `sj3d_engine` et `sj3d_tests` en Release. Depuis la racine du projet, les sélections suivantes vérifient le suivi et la chaîne de rendu.

```powershell
& .\build\Release\sj3d_tests.exe bubble_field
& .\build\Release\sj3d_tests.exe --warp bubble_field
& .\build\Release\sj3d_tests.exe bubble_chain
& .\build\Release\sj3d_tests.exe --warp bubble_chain
& .\build\Release\sj3d_tests.exe addon12_bubble_receipt
```

Le dernier contrôle utilise le jeu factice Direct3D 12, ReShade et DXGI sur carte graphique. Les tests qui lancent le jeu factice partagent le même dossier de sortie et s’exécutent en série. Les lectures synchrones de textures sont réservées au banc. Les paramètres temporels et les poids de cette expérience restent à évaluer en jeu.
