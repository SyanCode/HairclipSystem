<div align="center">

<img src="docs/banner.svg" alt="Hairclip : une barrette à cheveux avec un écran couleur" width="100%">

<br>

[![Release](https://img.shields.io/github/v/release/SyanCode/HairclipSystem?style=flat-square&color=111111&label=firmware)](https://github.com/SyanCode/HairclipSystem/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/SyanCode/HairclipSystem/firmware.yml?branch=main&style=flat-square&label=build)](https://github.com/SyanCode/HairclipSystem/actions/workflows/firmware.yml)
[![Licence MIT](https://img.shields.io/badge/licence-MIT-111111?style=flat-square)](LICENSE)
[![ESP32-S3](https://img.shields.io/badge/ESP32--S3-LilyGO%20T--Display--S3-d71921?style=flat-square)](https://github.com/Xinyuan-LilyGO/T-Display-S3)
[![Node.js](https://img.shields.io/badge/serveur-Node.js%20sans%20d%C3%A9pendance-111111?style=flat-square)](server/index.js)

**[Ouvrir l'appli](https://hairclip.sxncorp.fr)** &nbsp;·&nbsp;
**[Télécharger le firmware](https://github.com/SyanCode/HairclipSystem/releases/latest)** &nbsp;·&nbsp;
**[Documentation technique](#documentation-technique)**

</div>

<br>

Hairclip transforme une carte **LilyGO T-Display-S3** en barrette à cheveux connectée. Tu y
enregistres jusqu'à huit apparences (photo, GIF, extrait de vidéo, texte qui défile) et tu passes
de l'une à l'autre d'un appui sur la barrette. On la modifie depuis n'importe quel téléphone ou
ordinateur, **sans application à installer**, sans compte, et même sans internet.

<div align="center">
<table>
  <tr>
    <td align="center" width="33%"><img src="docs/app-apparences.png" alt="Apparences et aperçu en direct" width="250"></td>
    <td align="center" width="33%"><img src="docs/app-texte.png" alt="Réglages du texte et de la barrette" width="250"></td>
    <td align="center" width="33%"><img src="docs/app-wifi.png" alt="Gestion du Wi-Fi de la barrette" width="250"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>Apparences</b><br>aperçu fidèle à l'écran</sub></td>
    <td align="center"><sub><b>Texte et réglages</b><br>couleur, taille, défilement</sub></td>
    <td align="center"><sub><b>Wi-Fi</b><br>facultatif, réglable à tout moment</sub></td>
  </tr>
</table>
</div>

## Points forts

<table>
  <tr>
    <td width="50%" valign="top">
      <b>Trois façons de la modifier</b><br>
      En Wi-Fi direct depuis un téléphone, par câble USB depuis un ordinateur, ou à distance
      depuis le site. La même appli partout.
    </td>
    <td width="50%" valign="top">
      <b>Aucun réseau requis</b><br>
      La barrette crée son propre Wi-Fi et sert elle-même l'appli. Rien à configurer, aucune
      connexion internet nécessaire.
    </td>
  </tr>
  <tr>
    <td valign="top">
      <b>Huit apparences, un bouton</b><br>
      Photos, GIF, vidéos de 4 s, texte qui défile, combinés à volonté. Le changement est
      instantané, ou automatique toutes les N secondes.
    </td>
    <td valign="top">
      <b>La barrette fait référence</b><br>
      Tout est stocké sur la carte : elle affiche sa dernière apparence au démarrage, et l'appli
      retrouve toujours ce qui y est enregistré.
    </td>
  </tr>
  <tr>
    <td valign="top">
      <b>Conversion dans le navigateur</b><br>
      Cadrage, tramage ordonné et conversion RGB565 sont faits sur le téléphone : la barrette
      n'a plus qu'à afficher.
    </td>
    <td valign="top">
      <b>Pensée pour la batterie</b><br>
      Wi-Fi coupé automatiquement après usage, veille profonde en un appui, luminosité réglable.
    </td>
  </tr>
</table>

## Démarrage rapide

**1. Flasher la carte** : depuis Chrome ou Edge, sans rien installer.

1. Télécharge **`hairclip-firmware.bin`** dans la [dernière release](https://github.com/SyanCode/HairclipSystem/releases/latest).
2. Branche la carte en USB-C, ouvre **[esp.huhn.me](https://esp.huhn.me)**, clique **Connect** et choisis son port.
3. Ajoute le fichier à l'adresse **`0x0`**, clique **Program**, puis appuie sur `RST`.

> [!TIP]
> Si la carte n'apparaît pas : maintiens `BOOT`, appuie sur `RST`, relâche `BOOT`, puis recommence.

**Mettre à jour** : sur la barrette, `BOOT` → « Mise a jour ». Elle lit la dernière version sur GitHub
par le Wi-Fi enregistré, et garde tout. Avant la 0.18, un dernier passage par câble est nécessaire :
flashe ensemble `maj-0x8000.bin` à `0x8000` et `maj-0xe000.bin` à `0xe000`. N'utilise pas
`hairclip-firmware.bin` pour une mise à jour : il efface le Wi-Fi et l'appairage.

**2. Associer son téléphone** : une fois la barrette sur ton Wi-Fi, appuie sur `BOOT`, choisis
« Associer un téléphone » et scanne le QR avec l'appareil photo. Le site s'ouvre sur ta barrette et le
téléphone s'en souvient. Sans Wi-Fi, passe par « Wi-Fi direct » : un premier QR pour rejoindre le
Wi-Fi de la barrette, `BOOT`, puis un second pour ouvrir l'appli.

**3. Personnaliser** : ajoute tes apparences, touche **Envoyer**. C'est affiché.

## Trois façons de la modifier

| | Wi-Fi direct | Câble USB | À distance |
|---|---|---|---|
| **Depuis** | iPhone, Android, ordinateur | Ordinateur (Chrome, Edge) | Partout, sur hairclip.sxncorp.fr |
| **Internet** | Non | Non | Oui, pour la barrette et le téléphone |
| **Préparation** | Aucune | Aucune | Un Wi-Fi enregistré dans la barrette |
| **Comment** | Menu « Wi-Fi direct », puis scanner les deux QR | **Brancher en USB** sur le site | Lien **Utiliser aussi à distance** |

> [!NOTE]
> Safari ne donne aucun accès à l'USB : sur iPhone, la modification se fait en Wi-Fi direct ou à
> distance. Sur Android, l'USB dépend de la version de Chrome.

Les changements faits en direct ou en USB sont renvoyés au site dès que la barrette a internet :
le site affiche toujours ce qu'il y a réellement sur la barrette.

## Sur la barrette

| Bouton | Appui court | Appui long (3 s) |
|---|---|---|
| `BOOT` · GPIO 0 | Ouvre le menu ; dans le menu, choisit la ligne | Coupe le Wi-Fi direct |
| `IO14` · GPIO 14 | Apparence suivante ; dans le menu, ligne suivante | Éteint la barrette |

Au premier allumage, la barrette se présente en quelques écrans animés (ce qu'elle est, ses
boutons, sa batterie), puis affiche le QR pour la relier à un téléphone : pratique pour l'offrir.
**Apparences** : un texte (avec effet : arc-en-ciel, vague, rebond, clignotement, machine à écrire,
contour), l'**heure** (avec secondes ou date) ou un **compte à rebours** (« Noel dans 4j 03h 12m », puis
un message le jour J ; les secondes en option). Les 10 dernières secondes s'affichent en grand, puis
une minute de feux d'artifice salue le passage à zéro. La barrette se met à l'heure par internet, ou avec le téléphone à chaque envoi.
Chaque apparence peut avoir un **cadre** animé (néon, Noël, doré, guirlande, pixel art, cœurs,
pellicule, arc-en-ciel), et le passage d'une apparence à l'autre une **transition** (fondu, glisser,
rideau, stores, damier, cercle, glitch, flash blanc, ou au hasard).
**Câble depuis un téléphone** : sur Android, Chrome se relie à la barrette par câble (WebUSB), avec un
adaptateur OTG (USB-C mâle vers USB-A femelle) qui fait aussi passer le courant. Sur iPhone, aucun navigateur
n'a accès à l'USB : passe par le Bluetooth (appli Bluefy), le Wi-Fi direct ou internet.

**Bluetooth** : le site peut aussi se relier à la barrette en Bluetooth (Chrome ou Edge sur ordinateur
et Android ; sur iPhone, l'appli Bluefy, car Safari ne le permet pas). Mêmes possibilités qu'en USB, sans
fil ni Wi-Fi. Un téléphone déjà associé se connecte avec la clé de la barrette ; un nouveau doit être
accepté avec `BOOT` sur la barrette, et il est alors associé.

**Batterie** : une jauge en haut à droite de l'écran (seulement quand elle est faible, toujours, ou
jamais : réglable dans le menu ou sur le site), et sur le site. Le pourcentage suit la courbe de décharge
d'une LiPo. Vide, la barrette prévient puis s'éteint pour protéger la batterie.
Le bouton **Modèles** du site ajoute des apparences toutes faites (Noël, nouvel an, anniversaire, cœurs,
heure, badge prénom), avec des fonds animés dessinés par le site.

Pour offrir une barrette déjà configurée, choisis « Mode cadeau » dans le menu : elle s'éteint, et la
présentation se relance au prochain allumage.

**Mode éco** (menu de la barrette ou site, désactivé par défaut) : la puce passe de 240 à 80 MHz hors
transitions et envois, les animations à 25 images par seconde, et une image fixe n'est presque plus
redessinée. Le Bluetooth se coupe après 3 minutes sans téléphone (« Bluetooth » dans le menu le rallume)
et le Wi-Fi externe ne se rallume que toutes les 10 minutes pour prendre les changements du site.
La luminosité n'est pas touchée : la baisser à 40 % aide aussi beaucoup.

Le menu donne accès à l'apparence, l'association d'un téléphone (QR code), la luminosité, le changement automatique, le retournement de
l'écran, le Wi-Fi direct (QR codes), les infos (batterie, réseau, version), la présentation et l'extinction. Il se
ferme seul après 10 s. Les réglages changés ici sont renvoyés au site.

**Éteinte**, la barrette est en veille profonde : écran, son alimentation, rétroéclairage et radio
coupés. Pour la rallumer, maintiens `IO14` 1,5 s ; un simple effleurement la laisse éteinte.

> [!NOTE]
> Aucun logiciel ne peut couper complètement la batterie : la carte reste reliée à elle (pont de
> mesure de tension, régulateur), ce qui laisse une très faible consommation. Pour un vrai zéro
> pendant un long rangement, débranche la batterie ou ajoute un petit interrupteur sur son fil `+`.

Le Wi-Fi direct se coupe seul trois minutes après le départ du dernier téléphone. Un Wi-Fi externe
(box, partage de connexion) est facultatif : l'appli le propose à la première connexion et le
gère ensuite dans la section **Wi-Fi de la barrette**, avec trois réseaux mémorisés.

## Matériel

| Pièce | Référence conseillée | Remarque |
|---|---|---|
| Carte | LilyGO T-Display-S3, version sans broches soudées | ESP32-S3, écran 1,9" 170×320, 16 Mo flash, 8 Mo PSRAM |
| Batterie | LiPo 3,7 V protégée, 602535 (500 mAh), prise JST 1,25 mm | Cachée sous la carte (6×25×35 mm) |
| Support | Plaque acrylique transparente 30×70 mm, 2 à 3 mm | Ébauche de porte-clés en acrylique |
| Pince | Barrette française (automatique) vierge, 6 cm | Pas de clic-clac, qui ne se fermerait plus |
| Fixation | Colle forte, adhésif double face | Jamais de colle sur la batterie |

```
  ┌─────────────────────────────┐   carte T-Display-S3, écran vers le haut
  ├─────────────────────────────┤   batterie LiPo, isolée
  ╞═════════════════════════════╡   plaque acrylique
       ╰───────────────────╯         barrette, collée sous la plaque
```

> [!WARNING]
> **Batterie LiPo.** La carte recharge à environ 500 mA : prends une batterie de **500 mAh ou plus**.
> Vérifie la polarité avant de brancher (le fil rouge sur le `+` marqué près de la prise).
> **Ne recharge jamais la barrette pendant qu'elle est portée** : pose-la sur une surface qui ne
> brûle pas et reste à côté. Une batterie gonflée ne se réutilise pas.

Autonomie estimée (pas encore mesurée) : 3 à 4 h avec 500 mAh et la luminosité élevée, nettement
plus en la baissant. Pour ranger la barrette plusieurs semaines, débranche la batterie.

## Architecture

```mermaid
flowchart LR
    subgraph Navigateur
        A[Appli web<br/>conversion RGB565]
    end
    subgraph Barrette["Barrette · ESP32-S3"]
        L[localTask<br/>Wi-Fi direct + API locale]
        U[usbTask<br/>Web Serial]
        N[netTask<br/>synchro serveur]
        F[(LittleFS<br/>scène + médias)]
        D[loop<br/>affichage PSRAM]
    end
    S[Serveur Node.js<br/>hairclip.sxncorp.fr]

    A -- Wi-Fi direct --> L
    A -- câble USB --> U
    A -- HTTPS --> S
    S <-- long polling --> N
    L --> F
    U --> F
    N --> F
    F --> D
```

La même appli (`public/`) est servie par le site **et** embarquée dans le firmware. Elle détecte
où elle tourne et choisit son transport : API locale, USB ou serveur.

| Dossier | Contenu |
|---|---|
| [`firmware/`](firmware) | Programme de la barrette : PlatformIO, Arduino, TFT_eSPI, ArduinoJson |
| [`server/`](server) | Serveur Node.js sans aucune dépendance : appli, API, long polling |
| [`public/`](public) | Appli web en HTML, CSS et JavaScript, sans framework ni build |

## Documentation technique

<details>
<summary><b>Firmware : tâches et stockage</b></summary>

<br>

| Tâche | Cœur | Rôle |
|---|---|---|
| `loop` | 1 | Affichage via un sprite 320×170 en PSRAM, boutons, apparences |
| `netTask` | 0 | Wi-Fi externe, long polling, téléchargement et renvoi des médias |
| `localTask` | 0 | Point d'accès, serveur web et API locale |
| `usbTask` | 0 | Commandes reçues par le câble USB |

Les médias sont stockés dans LittleFS sous `/a/<sha256>.bin`, la scène dans `/scene.json`. Au
chargement, toutes les images de toutes les apparences sont copiées en PSRAM : changer d'apparence
ne demande aucune lecture en flash. `tools/embed_web.py` compresse `public/` en gzip et l'embarque
dans le firmware à chaque compilation.

</details>

<details>
<summary><b>Format de média HCF1</b></summary>

<br>

```
"HCF1" | largeur u16 | hauteur u16 | images u16 | réservé u16      little-endian
durée de chaque image en ms, u16 × images
images RGB565 big-endian, 320 × 170 × 2 octets chacune
```

48 images au plus, toutes apparences confondues (environ 5,2 Mo). Le big-endian correspond à
l'ordre d'octets des sprites TFT_eSPI : chaque image est copiée telle quelle dans le tampon.

</details>

<details>
<summary><b>Scène</b></summary>

<br>

```json
{
  "slides": [
    {
      "media": { "hash": "<sha256 d'un média envoyé>" },
      "bg": "#000000",
      "text": { "show": true, "content": "salut", "color": "#ffffff", "size": 2, "speed": 60, "position": "center" }
    }
  ],
  "brightness": 80,
  "flip": false,
  "stayOnline": true,
  "eco": false,
  "autoSwitch": 0
}
```

| Champ | Valeurs |
|---|---|
| `slides` | 1 à 8 apparences |
| `text.size` | 1 à 3 |
| `text.speed` | pixels par seconde ; 0 pour un texte fixe et centré |
| `text.position` | `top`, `center` ou `bottom` |
| `eco` | `true` pour le mode éco |
| `autoSwitch` | secondes entre deux apparences ; 0 pour le bouton seul |

</details>

<details>
<summary><b>API du serveur</b></summary>

<br>

Routes sous `/api/d/<id>/` avec `Authorization: Bearer <clé>`. L'identifiant (12 caractères
hexadécimaux) vient de l'adresse MAC ; la clé (32 caractères) est tirée au hasard au premier
démarrage. La première clé présentée par une barrette devient la sienne.

| Méthode | Route | Appelant | Rôle |
|---|---|---|---|
| `POST` | `hello` | barrette | S'annonce et s'enregistre au premier appel |
| `GET` | `poll?v=<version>` | barrette | Répond dès que la scène change (25 s max) |
| `GET` | `has?hashes=a,b` | barrette | Médias déjà présents sur le serveur |
| `GET` | `asset/<sha256>` | barrette, appli | Télécharge un média |
| `POST` | `asset` | barrette, appli | Envoie un média HCF1 |
| `PUT` | `scene` | barrette, appli | Change l'affichage |
| `GET` | `status` | appli | En ligne, batterie, version affichée |

</details>

<details>
<summary><b>API locale (Wi-Fi direct)</b></summary>

<br>

Mêmes routes sous `/api/local/`, sans clé : le réseau de la barrette est protégé par mot de passe.

| Méthode | Route | Rôle |
|---|---|---|
| `GET` | `status` | État, scène, Wi-Fi externe, lien d'appairage |
| `POST` | `asset` | Média en `multipart/form-data` |
| `GET` | `asset/<sha256>` | Télécharge un média |
| `PUT` | `scene` | Change l'affichage |
| `GET` | `wifi` · `wifi/scan` | État du Wi-Fi externe · réseaux visibles |
| `POST` | `wifi` · `wifi/forget` · `wifi/skip` | Ajouter `{ssid, password}` · oublier `{ssid}` · ne plus proposer |

</details>

<details>
<summary><b>Protocole USB</b></summary>

<br>

115 200 bauds. Une commande JSON par ligne ; chaque réponse est une ligne commençant par `@`,
le reste de la sortie série est ignoré.

| Commande | Réponse |
|---|---|
| `{"op":"status"}` | `@{"op":"status", …}` |
| `{"op":"get","hash":"…"}` | `@{"op":"get","size":n}` puis `n` octets |
| `{"op":"asset","size":n}` | `@{"op":"ready"}`, puis `n` octets par blocs de 16 Ko confirmés par `@{"op":"ack","got":…}`, puis `@{"op":"asset","hash":…}` |
| `{"op":"scene","size":n}` | `@{"op":"ready"}`, puis les `n` octets du JSON, puis `@{"op":"scene", …}` |

En cas d'erreur : `@{"ok":false,"error":"…"}`.

</details>

<details>
<summary><b>Héberger son propre serveur</b></summary>

<br>

```sh
npm start        # Node.js 18 ou plus, port 7110
```

| Variable | Défaut | Rôle |
|---|---|---|
| `PORT` | `7110` | Port HTTP |
| `DATA_DIR` | `~/.hairclip-data` | Barrettes et médias, hors du dossier de l'app |

Place un proxy HTTPS devant (nginx, Caddy) avec un délai d'au moins 60 s, la barrette gardant une
requête ouverte 25 s. Pour qu'une barrette utilise ton serveur, change `HC_SERVER` dans
`firmware/platformio.ini` et recompile.

</details>

<details>
<summary><b>Compiler et publier</b></summary>

<br>

```sh
cd firmware
pio run -t upload       # compile et flashe
pio device monitor      # journal série
```

Chaque push compile le firmware sur GitHub Actions. Sur `main`, une nouvelle valeur de
`FW_VERSION` dans `firmware/src/main.cpp` publie automatiquement la release, avec
`hairclip-firmware.bin` (image complète, `0x0`) et `firmware.bin` (application seule, `0x10000`).

</details>

## Limites connues

- Le texte utilise les polices FreeFont, limitées à l'ASCII : l'appli retire les accents et remplace les emojis par `?`.
- Une vidéo est découpée en 4 s au maximum, à 12 images par seconde.
- Si la barrette est modifiée à distance pendant qu'elle est hors ligne, puis sur place, la version faite sur place l'emporte.
- La barrette ne vérifie pas le certificat HTTPS du serveur ; sa clé ne donne accès qu'à son propre affichage.

## Licence

Distribué sous licence [MIT](LICENSE). Conçu par [Syan](https://github.com/SyanCode).
