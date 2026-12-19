# HairclipSystem

Une barrette à cheveux avec un petit écran couleur : texte qui défile, photo, GIF ou extrait de
vidéo, que tu changes depuis ton téléphone ou ton ordinateur.

- **Jusqu'à 8 apparences** enregistrées sur la barrette, avec un bouton pour passer de l'une à l'autre
  (ou un défilement automatique).
- **Trois façons de la modifier**, avec la même appli : en Wi-Fi direct (sans réseau ni internet),
  par câble USB depuis un ordinateur, ou à distance depuis
  [hairclip.sxncorp.fr](https://hairclip.sxncorp.fr).
- **Tout reste sur la barrette** : elle affiche sa dernière apparence au démarrage, même hors ligne,
  et l'appli retrouve toujours les apparences qui y sont enregistrées.
- Open source (MIT) : firmware, serveur et appli.

## Sommaire

1. [Matériel et montage](#matériel-et-montage)
2. [Installer le firmware](#installer-le-firmware)
3. [Utiliser la barrette](#utiliser-la-barrette)
4. [Sécurité de la batterie](#sécurité-de-la-batterie)
5. [Héberger son propre serveur](#héberger-son-propre-serveur)
6. [Pour les développeurs](#pour-les-développeurs)
7. [Limites connues](#limites-connues)

## Matériel et montage

| Pièce | Ce qu'il faut savoir |
|---|---|
| **LilyGO T-Display-S3** (ESP32-S3, écran 1,9" 170×320, 16 Mo flash, 8 Mo PSRAM) | Version « sans broches soudées » : aucune soudure |
| **Batterie LiPo 3,7 V protégée** (PCM), prise **JST 1,25 mm** 2 broches, **500 mAh ou plus** | Format 602535 (6×25×35 mm) : elle se cache sous la carte. Voir la [sécurité](#sécurité-de-la-batterie) |
| **Plaque acrylique transparente** environ 30×70 mm, 2 à 3 mm | Des « ébauches de porte-clés en acrylique 3×7 cm » font l'affaire |
| **Barrette française (automatique) vierge** de 6 cm | Pas de barrette clic-clac : elle ne se fermerait plus sous une plaque rigide |
| **Colle forte** et **adhésif double face** | La colle pour la barrette, l'adhésif pour la batterie et la carte |

Empilement, de bas en haut :

```
écran / carte T-Display-S3     ← posée sur la batterie (adhésif)
batterie LiPo                  ← isolée, jamais collée
plaque acrylique
barrette                       ← collée sous la plaque
```

Garde la prise USB-C accessible : elle sert à recharger et à modifier la barrette par câble.

## Installer le firmware

Le plus simple, sans rien installer, depuis Chrome ou Edge sur un ordinateur :

1. Télécharge **`hairclip-firmware.bin`** dans la
   [dernière release](https://github.com/SyanCode/HairclipSystem/releases/latest).
   C'est bien le `.bin` qu'il faut flasher, pas un zip.
2. Branche la carte avec un câble USB-C qui transfère les données.
3. Ouvre [esp.huhn.me](https://esp.huhn.me), clique **Connect** et choisis le port de la carte.
4. Choisis le fichier à l'adresse **`0x0`**, puis **Program**.
5. Débranche et rebranche la carte.

Si la carte n'apparaît pas : maintiens `BOOT`, appuie sur `RST`, relâche `BOOT`, puis recommence.
Mettre à jour le firmware conserve les apparences, les réseaux Wi-Fi et l'appairage.

Avec PlatformIO : `cd firmware && pio run -t upload`.

## Utiliser la barrette

### Les boutons

| Bouton | Appui court | Appui long (3 s) |
|---|---|---|
| `BOOT` (GPIO 0) | Allume le Wi-Fi de la barrette et affiche ses QR codes (Wi-Fi, puis appli), puis ferme | Coupe le Wi-Fi de la barrette |
| `IO14` (GPIO 14) | Apparence suivante | Éteint la barrette (un appui la rallume) |

### En Wi-Fi direct (iPhone, Android, ordinateur)

La barrette crée son propre réseau, protégé par mot de passe. Aucun internet n'est nécessaire.

1. Appuie sur `BOOT` (c'est automatique au tout premier démarrage) : un QR code s'affiche.
   Scanne-le pour rejoindre le Wi-Fi `Hairclip-XXXX`. Le téléphone le retient pour la suite.
2. Appuie encore sur `BOOT` et scanne le second QR, ou ouvre `http://192.168.4.1`
   (`hairclip.local` marche aussi sur iPhone et ordinateur).
3. Modifie tes apparences, puis **Envoyer** : c'est immédiat.

Le Wi-Fi de la barrette se coupe seul 3 minutes après le départ du dernier téléphone.
Pendant ce temps, iOS peut signaler un réseau « sans internet » : c'est normal, la 4G/5G prend le relais.

### Par câble USB (ordinateur)

Barrette branchée à l'ordinateur, ouvre [hairclip.sxncorp.fr](https://hairclip.sxncorp.fr) dans
**Chrome ou Edge** et clique **Brancher en USB**. Aucun appairage n'est nécessaire : l'appli lit
les apparences de la barrette et envoie tes changements par le câble, qui la recharge en même temps.

L'USB passe par Web Serial : Chrome et Edge sur ordinateur, et Chrome sur Android selon la version.
**Ce n'est pas possible depuis un iPhone** : Safari n'a pas d'accès à l'USB. Sur iPhone, utilise
le Wi-Fi direct.

### À distance (facultatif)

Pour changer l'affichage de loin, la barrette doit connaître un Wi-Fi qui a internet.

1. Dans l'appli en Wi-Fi direct, à la première ouverture, choisis **Choisir un Wi-Fi** (ou plus tard,
   dans la section **Wi-Fi de la barrette**). Elle retient trois réseaux, par exemple la box et le
   partage de connexion du téléphone, et prend celui qui capte le mieux.
2. Touche **Utiliser aussi à distance** : ce lien associe hairclip.sxncorp.fr à ta barrette.
   Ouvre-le une fois revenu sur ton Wi-Fi ou ta 4G.

Les changements faits en direct ou en USB sont renvoyés au site dès que la barrette a internet :
le site montre toujours ce qu'il y a sur la barrette.

Si tu désactives **Rester connectée**, la barrette coupe le Wi-Fi externe une fois l'affichage
reçu, pour économiser la batterie. Un appui sur `BOOT` la reconnecte.

## Sécurité de la batterie

La carte recharge la batterie par l'USB-C à environ 500 mA. Une LiPo ne devrait pas être
chargée au-delà de sa capacité par heure (1C) : **prends 500 mAh ou plus**. Une petite batterie
de 150 mAh marche, mais elle chauffe et s'use à chaque recharge.

- Vérifie la polarité avant de brancher : sur les prises JST 1,25, le rouge et le noir ne sont pas
  toujours dans le même ordre. Le fil rouge doit arriver sur le `+` marqué à côté de la prise.
- **Ne recharge jamais la barrette pendant qu'elle est portée.** Recharge-la posée sur une surface
  qui ne brûle pas, en restant à côté.
- Isole la batterie du métal de la barrette, et ne la colle pas.
- Une batterie gonflée ne se réutilise pas : dépose-la dans un point de collecte.

Autonomie estimée, pas encore mesurée : 3 à 4 h avec une 500 mAh et la luminosité élevée, nettement
plus en baissant la luminosité. Éteinte (`IO14` maintenu), la carte consomme encore un peu :
pour la ranger plusieurs semaines, débranche la batterie.

## Héberger son propre serveur

Le serveur (`server/`) sert l'appli et relaie les changements à distance. Il n'a aucune dépendance.

```sh
npm start            # Node.js 18 ou plus, port 7110
```

| Variable | Défaut | Rôle |
|---|---|---|
| `PORT` | `7110` | Port HTTP |
| `DATA_DIR` | `~/.hairclip-data` | Barrettes et médias, à garder hors du dossier de l'app |

Place un proxy HTTPS devant (nginx, Caddy) avec un délai d'au moins 60 s : la barrette garde une
requête ouverte 25 s (long polling). Pour qu'une barrette utilise ton serveur, change `HC_SERVER`
dans `firmware/platformio.ini` et recompile.

## Pour les développeurs

### Organisation

```
firmware/   programme de la barrette (PlatformIO, Arduino, TFT_eSPI, ArduinoJson)
  src/main.cpp          affichage, Wi-Fi direct, USB, synchro avec le serveur
  tools/embed_web.py    embarque public/ dans le firmware (gzip) à chaque compilation
server/     serveur Node.js sans dépendance
public/     appli web (HTML, CSS, JS sans framework), servie par le serveur ET par la barrette
```

L'appli détecte où elle tourne : servie par la barrette (`192.168.4.1`), elle parle à l'API locale ;
sur le site, au serveur, ou à la barrette par USB si elle est branchée.

### Architecture du firmware

| Tâche | Cœur | Rôle |
|---|---|---|
| `loop` | 1 | Affichage (sprite 320×170 en PSRAM), boutons, apparences |
| `netTask` | 0 | Wi-Fi externe, long polling vers le serveur, téléchargement et renvoi des médias |
| `localTask` | 0 | Wi-Fi direct : point d'accès, serveur web et API locale |
| `usbTask` | 0 | Commandes reçues par le câble USB |

Les médias sont stockés dans LittleFS (`/a/<sha256>.bin`) et la scène dans `/scene.json`. Au
chargement, toutes les images de toutes les apparences sont copiées en PSRAM : changer
d'apparence est instantané.

### Format de média HCF1

La conversion (cadrage, tramage ordonné, RGB565) est faite dans le navigateur ; la barrette et
le serveur ne font que stocker et afficher.

```
"HCF1" | largeur u16 | hauteur u16 | images u16 | réservé u16     (little-endian)
durée de chaque image en ms, u16 × images
images en RGB565 big-endian, 320 × 170 × 2 octets chacune
```

48 images au plus, toutes apparences confondues (environ 5,2 Mo). Le big-endian correspond à
l'ordre d'octets des sprites TFT_eSPI : chaque image est copiée telle quelle dans le tampon.

### Scène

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
  "autoSwitch": 0
}
```

De 1 à 8 apparences. `size` va de 1 à 3 ; `speed` est en pixels par seconde (0 : texte fixe et
centré) ; `position` vaut `top`, `center` ou `bottom` ; `autoSwitch` est en secondes (0 : au bouton).

### API du serveur

Routes sous `/api/d/<id>/`, avec `Authorization: Bearer <clé>`. L'`<id>` (12 caractères hexa)
vient de l'adresse MAC ; la clé (32 caractères hexa) est tirée au hasard au premier démarrage.
La première clé présentée par une barrette devient la sienne.

| Méthode | Route | Appelée par | Rôle |
|---|---|---|---|
| `POST` | `hello` | barrette | S'annonce (et s'enregistre au premier appel) |
| `GET` | `poll?v=<version>` | barrette | Renvoie la scène dès qu'elle change (25 s max) |
| `GET` | `has?hashes=a,b` | barrette | Médias déjà présents, avant de renvoyer une scène faite en direct |
| `GET` | `asset/<sha256>` | barrette, appli | Télécharge un média |
| `POST` | `asset` | barrette, appli | Envoie un média HCF1 |
| `PUT` | `scene` | barrette, appli | Change l'affichage |
| `GET` | `status` | appli | En ligne, batterie, version affichée |

### API locale (Wi-Fi direct)

Mêmes routes sous `/api/local/`, sans clé : le réseau de la barrette est protégé par mot de
passe. `status`, `asset` (en `multipart/form-data`), `asset/<sha256>`, `scene`, et pour le Wi-Fi
externe : `GET wifi`, `GET wifi/scan`, `POST wifi` (`{"ssid","password"}`),
`POST wifi/forget` (`{"ssid"}`), `POST wifi/skip`.

### Protocole USB

115 200 bauds. Une commande JSON par ligne ; chaque réponse est une ligne qui commence par `@`
(le reste de la ligne série est ignoré).

| Commande | Réponse |
|---|---|
| `{"op":"status"}` | `@{"op":"status",...}`, comme l'API locale |
| `{"op":"get","hash":"…"}` | `@{"op":"get","size":n}` puis `n` octets |
| `{"op":"asset","size":n}` | `@{"op":"ready"}` ; envoyer `n` octets par blocs de 16 Ko, chacun confirmé par `@{"op":"ack","got":…}` ; puis `@{"op":"asset","hash":…}` |
| `{"op":"scene","size":n}` | `@{"op":"ready"}` ; envoyer les `n` octets du JSON ; puis `@{"op":"scene",...}` |

Une erreur répond `@{"ok":false,"error":"…"}`.

### Releases

Chaque push compile le firmware sur GitHub Actions. Sur `main`, une nouvelle valeur de
`FW_VERSION` (dans `firmware/src/main.cpp`) publie automatiquement la release correspondante,
avec `hairclip-firmware.bin` (image complète, `0x0`) et `firmware.bin` (application seule, `0x10000`).

## Limites connues

- Le texte n'utilise que l'ASCII (polices FreeFont) : l'appli retire les accents et remplace
  les emojis par `?`.
- Une vidéo est découpée en 4 s maximum, à 12 images par seconde.
- Si la barrette est modifiée à distance pendant qu'elle est hors ligne, puis en direct ou en USB,
  c'est la version faite sur place qui l'emporte quand elle se reconnecte.
- La barrette ne vérifie pas le certificat HTTPS du serveur ; sa clé ne donne accès qu'à son propre
  affichage.

## Licence

MIT, voir [LICENSE](LICENSE).
