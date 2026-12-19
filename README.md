# HairclipSystem

Une barrette à cheveux avec un écran couleur, pilotée depuis le téléphone en Wi-Fi :
texte défilant, GIF, photo ou extrait de vidéo. On peut préparer jusqu'à 8 apparences et passer
de l'une à l'autre avec un bouton de la barrette.

Le projet tient en trois morceaux :

| Dossier | Rôle |
|---|---|
| `firmware/` | Programme de la carte LilyGO T-Display-S3 (PlatformIO, Arduino) |
| `server/` | Serveur Node.js sans dépendance : fait le lien entre la webapp et la barrette |
| `public/` | Webapp (HTML/CSS/JS sans framework), servie par le serveur |

Instance publique : **https://hairclip.sxncorp.fr**

## Comment ça marche

Deux façons de changer l'affichage, avec la même webapp :

```
Mode direct   téléphone ──(Wi-Fi « Hairclip-XXXX »)──▶ barrette (sert elle-même la webapp)
À distance    téléphone ──▶ hairclip.sxncorp.fr ◀──(Wi-Fi, long polling)── barrette
```

**Mode direct** (par défaut, aucun réseau à configurer) : la barrette crée son propre Wi-Fi
protégé par mot de passe et sert la webapp sur `http://192.168.4.1` (ou `hairclip.local`).
Ça marche sur iPhone comme sur Android, sans internet. Le Wi-Fi de la barrette s'allume avec
`BOOT` et se coupe seul 3 minutes après le départ du dernier téléphone.

**À distance** (facultatif) : si on enregistre un Wi-Fi dans la barrette (box ou partage de
connexion), elle se connecte aussi au serveur et reçoit ce qu'on envoie depuis le site, de loin.

1. Dans la webapp, tu prépares une ou plusieurs apparences : un fond (photo, GIF, vidéo ou
   couleur) et un texte pour chacune.
2. Le navigateur convertit lui-même le média au format de l'écran (320×170, RGB565, tramage
   ordonné) et l'envoie au serveur. Le serveur ne fait aucun traitement d'image.
3. La barrette garde une requête ouverte vers le serveur (long polling). Dès qu'une nouvelle
   scène arrive, elle télécharge les médias manquants, les enregistre en flash et les charge
   tous en PSRAM : changer d'apparence est instantané.
4. Le texte est dessiné par la barrette elle-même, par-dessus le fond, pour défiler sans
   saccade quelle que soit sa longueur.

Le dernier affichage reçu est stocké sur la carte : la barrette le montre au démarrage,
même sans Wi-Fi.

## Matériel

| Pièce | Notes |
|---|---|
| LilyGO T-Display-S3 (ESP32-S3, écran 1,9" ST7789, 16 Mo flash, 8 Mo PSRAM) | Version sans broches soudées : rien à souder |
| Batterie LiPo 3,7 V **protégée** (PCM), prise **JST 1,25 mm** 2 broches | Voir la section batterie |
| Plaque acrylique transparente ~30×70 mm | Des « ébauches de porte-clés » en acrylique font l'affaire |
| Barrette française (automatique) vierge de 6 cm | Pas de barrette clic-clac : elle doit pouvoir se fermer sous une plaque rigide |
| Adhésif double face transparent + colle forte | Colle pour la barrette sous la plaque, adhésif pour la batterie et la carte |

Empilement, de bas en haut : barrette → plaque → batterie → carte (écran vers le haut).

### Batterie : à lire

La carte recharge la batterie par l'USB-C à environ 500 mA. Une LiPo ne devrait pas être
chargée au-delà de sa capacité par heure (1C) : **prends 500 mAh ou plus**. Une 150 mAh
fonctionne mais s'use vite et chauffe à chaque recharge.

- Vérifie la polarité avant de brancher : les prises JST 1,25 ne sont pas standardisées et
  certaines batteries ont le rouge et le noir inversés par rapport aux marques `+`/`−` de la carte.
- Ne recharge jamais la barrette pendant qu'elle est portée. Recharge-la posée sur une surface
  non inflammable, en restant à côté.
- Isole la batterie du métal de la barrette et ne la colle pas : un adhésif suffit.
- Une batterie gonflée ne se réutilise pas.

Autonomie estimée (pas encore mesurée) : de l'ordre de 4 h avec une 500 mAh, Wi-Fi actif et luminosité
élevée. Baisser la luminosité et désactiver « Rester connectée » l'allonge nettement.

## Firmware

### Compiler et flasher

Avec [PlatformIO](https://platformio.org/) :

```sh
cd firmware
pio run -t upload
pio device monitor   # journal série, facultatif
```

Sans rien installer : télécharge `hairclip-firmware.bin` dans les
[Releases](https://github.com/SyanCode/HairclipSystem/releases/latest), puis flashe-le à l'adresse
`0x0` depuis Chrome ou Edge sur [esp.huhn.me](https://esp.huhn.me/) (Connect → choisir le port →
fichier à `0x0` → Program), et appuie sur `RST`.

Chaque push compile le firmware sur GitHub Actions ; sur `main`, changer `FW_VERSION` dans
`firmware/src/main.cpp` publie la release correspondante.

Si la carte n'apparaît pas en USB : maintiens `BOOT`, appuie sur `RST`, relâche `BOOT`, puis
relance le flash.

Pour utiliser ton propre serveur, change `HC_SERVER` dans `firmware/platformio.ini`.

### Utilisation

1. Appuie sur `BOOT` (au tout premier démarrage, c'est automatique) : la barrette allume son
   Wi-Fi `Hairclip-XXXX` et affiche un QR code. Scanne-le pour t'y connecter.
2. Appuie encore sur `BOOT` : le second QR ouvre l'appli (`http://192.168.4.1`).
3. Change l'affichage et touche **Envoyer** : c'est immédiat.

À la première ouverture, l'appli propose de connecter la barrette à un Wi-Fi externe (box ou
partage de connexion). C'est facultatif : **Plus tard** garde le mode direct seul. La section
**Wi-Fi de la barrette** permet ensuite à tout moment de voir le réseau utilisé, d'en ajouter
(trois au plus, la barrette prend celui qui capte le mieux), d'en changer ou d'en oublier.
**Utiliser aussi à distance** associe ensuite hairclip.sxncorp.fr à la barrette.

La barrette fait référence : ce qui est modifié en direct est renvoyé au site (médias
compris) dès qu'elle a internet. Le site et l'appli en direct montrent donc toujours les
apparences qui sont réellement sur la barrette, prêtes à être modifiées.

### Boutons

| Bouton | Appui court | Appui long (3 s) |
|---|---|---|
| `BOOT` (GPIO 0) | Mode direct : allume le Wi-Fi de la barrette, QR du Wi-Fi, puis QR de l'appli, puis ferme | Coupe le Wi-Fi de la barrette |
| `IO14` (GPIO 14) | Apparence suivante | Éteint la barrette |

Les apparences peuvent aussi défiler seules (réglage « Changer d'apparence » dans la webapp).

### Éteindre

`IO14` maintenu 3 s met la barrette en veille profonde : écran, rétroéclairage et Wi-Fi
coupés. Un appui sur `IO14` la rallume sur la même apparence. La carte n'a pas d'interrupteur :
en veille, elle consomme encore un peu (la batterie se vide en plusieurs jours, pas en heures).
Pour la ranger longtemps, débranche la batterie.

## Serveur et webapp

```sh
npm start            # écoute sur le port 7110
```

| Variable | Défaut | Rôle |
|---|---|---|
| `PORT` | `7110` | Port HTTP |
| `DATA_DIR` | `~/.hairclip-data` | Barrettes et médias. Hors du dossier de l'app pour survivre aux déploiements |

Mettre un reverse proxy HTTPS devant (nginx, Caddy). Le long polling dure 25 s : un délai de
proxy d'au moins 60 s suffit.

### API

La barrette expose la même API en mode direct, sous `/api/local/` et sans clé (le Wi-Fi est
protégé par mot de passe) : `status`, `asset` (envoi en `multipart/form-data`), `asset/<sha256>`,
`scene`, et pour le Wi-Fi externe : `GET wifi` (état et réseaux enregistrés), `GET wifi/scan`,
`POST wifi` (`{"ssid","password"}`, connexion immédiate), `POST wifi/forget` (`{"ssid"}`) et
`POST wifi/skip`.

Sur le serveur, toutes les routes sont sous `/api/d/<id>/` et demandent `Authorization: Bearer <clé>`.
`<id>` (12 caractères hexa) vient de l'adresse MAC de la carte ; la clé (32 caractères hexa) est
tirée au hasard au premier démarrage ; l'appli en direct la transmet au site par le lien
« Utiliser aussi à distance ». La première clé
présentée par une barrette devient la sienne.

| Méthode | Route | Appelée par | Rôle |
|---|---|---|---|
| `POST` | `hello` | barrette | S'annonce, enregistre la barrette au premier appel |
| `GET` | `poll?v=<version>` | barrette | Renvoie la scène dès qu'elle change (25 s max) |
| `GET` | `asset/<sha256>` | barrette, webapp | Télécharge un média |
| `POST` | `asset` | webapp | Envoie un média au format HCF1 |
| `PUT` | `scene` | webapp | Change l'affichage (voir ci-dessous) |
| `GET` | `status` | webapp | En ligne, batterie, version affichée |
| `GET` | `has?hashes=a,b` | barrette | Médias déjà sur le serveur, avant de renvoyer une scène faite en direct |

La barrette ajoute `mv` (tension batterie), `usb`, `rssi` et `v` (version affichée) à ses
requêtes ; la webapp s'en sert pour l'état et la confirmation de réception.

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

De 1 à 8 apparences. `size` va de 1 à 3, `speed` en pixels par seconde (0 : texte fixe et
centré), `position` vaut `top`, `center` ou `bottom`, `autoSwitch` en secondes (0 : au bouton).
Les médias de toutes les apparences totalisent 48 images au maximum, pour tenir ensemble dans
la PSRAM.

### Format de média HCF1

```
"HCF1" | largeur u16 | hauteur u16 | images u16 | réservé u16     (little-endian)
durée de chaque image en ms, u16 × images
images en RGB565 big-endian, 320 × 170 × 2 octets chacune
```

Au plus 48 images (environ 5,2 Mo), toutes apparences confondues. Le big-endian correspond à l'ordre d'octets des sprites
TFT_eSPI : la barrette copie chaque image telle quelle dans son tampon.

## Limites connues

- Le texte n'utilise que l'ASCII (polices FreeFont) : la webapp retire les accents et
  remplace les emojis par `?`.
- Une vidéo est découpée en 4 s maximum, à 12 images par seconde.
- La barrette ne vérifie pas le certificat HTTPS du serveur. La clé ne donne accès qu'à
  l'affichage de cette barrette.

## Licence

MIT, voir [LICENSE](LICENSE).
