<div align="center">

<img src="docs/banner.svg" alt="Hairclip : une barrette à cheveux avec un écran couleur" width="100%">

<br>

[![Release](https://img.shields.io/github/v/release/SyanCode/HairclipSystem?style=flat-square&color=111111&label=firmware)](https://github.com/SyanCode/HairclipSystem/releases/latest)
[![Build](https://img.shields.io/github/actions/workflow/status/SyanCode/HairclipSystem/firmware.yml?branch=main&style=flat-square&label=build)](https://github.com/SyanCode/HairclipSystem/actions/workflows/firmware.yml)
[![Licence MIT](https://img.shields.io/badge/licence-MIT-111111?style=flat-square)](LICENSE)
[![ESP32-S3](https://img.shields.io/badge/ESP32--S3-LilyGO%20T--Display--S3-d71921?style=flat-square)](https://github.com/Xinyuan-LilyGO/T-Display-S3)
[![Node.js](https://img.shields.io/badge/serveur-Node.js%20sans%20d%C3%A9pendance-111111?style=flat-square)](server/index.js)

**[Ouvrir l'appli](https://hairclip.sxncorp.fr)** &nbsp;·&nbsp;
**[Installer sur une carte](https://hairclip.sxncorp.fr/installer)** &nbsp;·&nbsp;
**[Documentation technique](#documentation-technique)**

</div>

<br>

Hairclip transforme une carte **LilyGO T-Display-S3** en barrette à cheveux connectée. Tu y
enregistres jusqu'à huit apparences (photo, GIF, vidéo, texte avec accents et emojis, heure, décompte) et tu passes
de l'une à l'autre d'un appui sur la barrette. On la modifie depuis n'importe quel téléphone ou
ordinateur, **sans application à installer**, sans compte, et même sans internet.

<div align="center">
<table>
  <tr>
    <td align="center" width="33%"><img src="docs/app-apparences.png" alt="Apparences et aperçu en direct" width="250"></td>
    <td align="center" width="33%"><img src="docs/app-fond.png" alt="Choix du fond" width="250"></td>
    <td align="center" width="33%"><img src="docs/app-barrette.png" alt="Réglages de la barrette" width="250"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>Apparences</b><br>aperçu fidèle, modèles tout faits</sub></td>
    <td align="center"><sub><b>Fond</b><br>photo, animations, cadres</sub></td>
    <td align="center"><sub><b>Barrette</b><br>luminosité, extinction, connexion</sub></td>
  </tr>
</table>
</div>

## Points forts

<table>
  <tr>
    <td width="50%" valign="top">
      <b>Partout la même appli</b><br>
      En Bluetooth, en Wi-Fi direct, par câble USB ou à distance depuis le site.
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
      Extinction automatique, veille profonde, économie du Wi-Fi, luminosité réduite quand la batterie
      est presque vide.
    </td>
  </tr>
</table>

## Démarrage rapide

**1. Installer le firmware** : ouvre **[hairclip.sxncorp.fr/installer](https://hairclip.sxncorp.fr/installer)**
dans Chrome ou Edge sur un ordinateur, branche la carte en USB-C et suis les trois étapes. Apparences,
Wi-Fi et téléphones associés sont conservés si la carte avait déjà Hairclip.

**2. Relier son téléphone** : maintiens `BOOT` et scanne le QR code affiché. Ou, dans Chrome, touche
**Relier ma barrette** sur [le site](https://hairclip.sxncorp.fr) (Bluetooth).

**3. Personnaliser** : ajoute tes apparences, touche **Envoyer à la barrette**. C'est affiché.

> [!NOTE]
> Une barrette antérieure à la 0.17 doit passer **une fois** par l'installeur, car le découpage de la
> mémoire a changé. Ensuite, les mises à jour se font sans fil, depuis le site.

## Quatre façons de la modifier

| | Bluetooth | Wi-Fi direct | Câble USB | À distance |
|---|---|---|---|---|
| **Depuis** | Chrome, Edge ; iPhone avec l'appli Bluefy | Tout téléphone ou ordinateur | Chrome, Edge ; Android avec un adaptateur OTG | Partout |
| **Internet** | Pour ouvrir le site | Non | Pour ouvrir le site | Oui, des deux côtés |
| **Comment** | **Relier ma barrette** | Maintenir `BOOT`, scanner les QR | **Relier par câble** (automatique ensuite) | Donner un Wi-Fi à la barrette |

Un téléphone jamais associé doit être accepté avec `BOOT` sur la barrette lors d'une liaison Bluetooth.
Sur iPhone, Safari n'a accès ni au Bluetooth ni à l'USB : utilise le Wi-Fi direct, internet ou Bluefy.

Les changements faits sur place sont renvoyés au site dès que la barrette a internet :
le site affiche toujours ce qu'il y a réellement sur la barrette.

## Sur la barrette

| Bouton | Appui court | Maintenu |
|---|---|---|
| `BOOT` · GPIO 0 | Ouvre le menu ; dans le menu, choisit la ligne | 1,2 s : relier un téléphone (QR code) |
| `IO14` · GPIO 14 | Apparence suivante ; dans le menu, ligne suivante | 3 s : éteint la barrette |

Au premier allumage, la barrette se présente en quelques écrans, puis affiche le QR code pour la relier.
« Mode cadeau », dans les réglages du menu, relance cette présentation au prochain allumage.

**Apparences** : un texte sur une ou plusieurs lignes, l'**heure** ou un **décompte** (les 10 dernières
secondes en grand, puis un feu d'artifice), sur une couleur, une photo, un GIF, une vidéo ou une
**animation** (neige, étoiles, confettis, cœurs, bulles, Matrix, aurore). Le texte a quatre tailles, six
effets, les accents et les emojis. S'y ajoutent un **cadre** animé et une **transition** d'une apparence à
l'autre. La barrette se met à l'heure par internet, ou avec le téléphone à chaque envoi.

**Batterie** : la jauge s'affiche si elle est faible, toujours ou jamais. À 15 %, la luminosité est
limitée ; vide, la barrette prévient puis s'éteint. Elle peut aussi s'éteindre seule après un délai.

**Menu** : relier un téléphone, luminosité, réglages, éteindre. Les réglages changés ici sont renvoyés au site.

**Éteinte**, la barrette est en veille profonde : écran, son alimentation, rétroéclairage et radio
coupés. Pour la rallumer, maintiens `IO14` 1,5 s ; un simple effleurement la laisse éteinte.

> [!NOTE]
> Aucun logiciel ne peut couper complètement la batterie : la carte reste reliée à elle (pont de
> mesure de tension, régulateur), ce qui laisse une très faible consommation. Pour un vrai zéro
> pendant un long rangement, débranche la batterie ou ajoute un petit interrupteur sur son fil `+`.

Le Wi-Fi direct se coupe seul trois minutes après le départ du dernier téléphone. Un Wi-Fi externe
(box, partage de connexion) est facultatif : l'appli le propose à la première connexion et le
gère ensuite dans l'onglet **Barrette**, avec trois réseaux mémorisés.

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

L'écran est dessiné par `src/render.h`, et l'aperçu du site par son jumeau `public/render.js` : tout
changement se fait dans les deux. `src/fonts.h` est produit par `tools/make_fonts.py`. `test/render_test.cpp`
exécute le rendu sur un ordinateur, sans carte.

</details>

<details>
<summary><b>Mises à jour</b></summary>

<br>

À chaque nouvelle version sur `main`, la CI dépose sur la branche `firmware` du dépôt `latest.json`
(`version`, `size`, `sha256`), `app-<version>.bin` et `full-<version>.bin`. Le site et les barrettes les
lisent directement sur `raw.githubusercontent.com` : un navigateur n'a pas le droit de lire les fichiers
d'une release.

La mémoire contient deux emplacements de 1,5 Mo. La nouvelle version s'écrit dans l'emplacement libre,
son empreinte est vérifiée, et la barrette revient seule à l'ancienne si la nouvelle ne démarre pas.
En Wi-Fi, la barrette télécharge elle-même en vérifiant le certificat de GitHub ; en USB ou en Bluetooth,
c'est le navigateur qui lui passe le fichier.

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
      "kind": "text",
      "fx": "snow",
      "frame": "none",
      "text": { "show": true, "content": "salut 👋", "color": "#ffffff", "size": 2, "speed": 70, "position": "center", "effect": "none" },
      "emoji": { "👋": "<largeur, hauteur, pixels ARGB4444, en base64>" }
    }
  ],
  "brightness": 80,
  "flip": false,
  "stayOnline": true,
  "autoSwitch": 0,
  "autoOff": 0
}
```

| Champ | Valeurs |
|---|---|
| `slides` | 1 à 8 apparences |
| `kind` | `text`, `clock` ou `countdown` |
| `fx` | `none`, `snow`, `stars`, `confetti`, `hearts`, `bubbles`, `matrix`, `aurora` |
| `emoji` | images des emojis du texte, dessinées par le navigateur (12 au plus) |
| `text.size` | 1 à 4 |
| `text.speed` | pixels par seconde ; 0 pour un texte fixe et centré |
| `text.position` | `top`, `center` ou `bottom` |
| `autoSwitch` | secondes entre deux apparences ; 0 pour le bouton seul |
| `autoOff` | minutes avant l'extinction ; 0 pour jamais |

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
| `POST` | `update` | appli | Demande à la barrette d'installer `{v, size, sha256}` |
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
<summary><b>Protocole USB et Bluetooth</b></summary>

<br>

115 200 bauds. Une commande JSON par ligne ; chaque réponse est une ligne commençant par `@`,
le reste de la sortie série est ignoré.

| Commande | Réponse |
|---|---|
| `{"op":"status"}` | `@{"op":"status", …}` |
| `{"op":"get","hash":"…"}` | `@{"op":"get","size":n}` puis `n` octets |
| `{"op":"asset","size":n}` | `@{"op":"ready"}`, puis `n` octets par blocs de 16 Ko confirmés par `@{"op":"ack","got":…}`, puis `@{"op":"asset","hash":…}` |
| `{"op":"scene","size":n}` | `@{"op":"ready"}`, puis les `n` octets du JSON, puis `@{"op":"scene", …}` |
| `{"op":"ota","size":n,"sha256":"…"}` | Comme `asset`, puis `@{"op":"ota","ok":true}` et redémarrage |
| `{"op":"wifi"}` · `wifi-scan` · `wifi-add` · `wifi-forget` · `wifi-skip` | Mêmes réglages que par l'API locale |

En cas d'erreur : `@{"ok":false,"error":"…"}`.

</details>

<details>
<summary><b>Héberger son propre serveur</b></summary>

<br>

```sh
npm start        # Node.js 18 ou plus, port 7110
npm test
```

| Variable | Défaut | Rôle |
|---|---|---|
| `PORT` | `7110` | Port HTTP |
| `DATA_DIR` | `~/.hairclip-data` | Barrettes et médias, hors du dossier de l'app |

Place un proxy HTTPS devant (nginx, Caddy) avec un délai d'au moins 60 s, la barrette gardant une
requête ouverte 25 s. Pour qu'une barrette utilise ton serveur, change `HC_SERVER` dans
`firmware/platformio.ini` et recompile. Pour tes propres mises à jour, change aussi `HC_FIRMWARE`
(`firmware/src/main.cpp`), `FIRMWARE_URL` (`public/app.js`) et `SOURCE` (`public/installer.js`).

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

- Le texte couvre l'alphabet latin d'Europe de l'Ouest et les emojis ; les autres écritures s'affichent en `?`.
- Une vidéo est découpée en 4 s au maximum, à 12 images par seconde.
- Si la barrette est modifiée à distance pendant qu'elle est hors ligne, puis sur place, la version faite sur place l'emporte.
- La barrette ne vérifie pas le certificat HTTPS du serveur (elle vérifie celui de GitHub pour les mises à jour) ; sa clé ne donne accès qu'à son propre affichage.

## Licence

Distribué sous licence [MIT](LICENSE). Conçu par [Syan](https://github.com/SyanCode).
