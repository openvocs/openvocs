/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                http://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. https://openvocs.org

        ------------------------------------------------------------------------
*//**

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include "ov_format_ogg.c"
#include <ov_base/ov_string.h>
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

static int test_ov_format_ogg_install(void) {

    testrun(ov_format_ogg_install(0));
    ov_format_registry_clear(0);

    ov_format_registry *registry = ov_format_registry_create();
    testrun(0 != registry);

    testrun(ov_format_ogg_install(registry));
    registry = ov_format_registry_clear(registry);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ssize_t write_chunk_to(ov_format *oggf, char const *str) {

    size_t len = strlen(str);

    ov_buffer *buf = ov_buffer_create(len);
    ov_buffer_set(buf, str, len);

    ssize_t written_octets = ov_format_payload_write_chunk(oggf, buf);

    buf = ov_buffer_free(buf);

    return written_octets;
}

/*----------------------------------------------------------------------------*/

static uint8_t const *skip_to_next_page(uint8_t const *current_page,
                                        uint8_t const *mem,
                                        size_t *memlen_bytes) {

    if ((0 == current_page) || (0 == memlen_bytes) || (0 == *memlen_bytes)) {
        return 0;
    } else {

        uint8_t no_segments = current_page[26];

        size_t payload_length = no_segments;

        for (uint8_t segment = 0; segment < no_segments; ++segment) {

            payload_length += current_page[27 + segment];
        }

        size_t bytes_to_skip = payload_length + 27;

        fprintf(stderr, "Skipping %zu bytes to next page\n", bytes_to_skip);

        current_page += bytes_to_skip;

        /* The length is 27 + payload length, it must not wrap: else the
         * end of the data is never found */

        if (current_page >= mem + *memlen_bytes) {

            // We reached the end of our mem block and hence input data
            return 0;
        } else {
            return current_page;
        }
    }
}

/*----------------------------------------------------------------------------*/

static bool check_ogg_integrity(uint8_t const *mem, size_t memlen_bytes) {

    uint8_t const *last_page = mem;
    uint8_t const *current_page = mem;

    // First page MUST have 'begin of stream' set
    // MUST NOT have 'continuation' set
    // Might have 'end of stream' set if there is only one page
    if ((0x02 != (0x02 & current_page[5])) ||
        (0x01 == (0x01 & current_page[5]))) {
        return false;
    }

    size_t bytes_remaining = memlen_bytes;

    current_page = skip_to_next_page(current_page, mem, &bytes_remaining);

    while (current_page) {

        if (0 != memcmp(current_page, "OggS", 4)) {
            return false;
        }

        last_page = current_page;
        current_page = skip_to_next_page(current_page, mem, &bytes_remaining);

        if ((0 != current_page) && (0 != (0x04 & last_page[5]))) {
            return false;
        }
    }

    return (0 != last_page) && (0x04 == (0x04 & last_page[5]));
}

/*----------------------------------------------------------------------------*/

int test_impl_write_chunk(void) {

    ov_format_ogg_install(0);

    ov_format_ogg_options options = {

        .chunk_length_ms = 20,
        .samplerate_hz = 48000,

    };

    char const *fname = "/tmp/test_impl_chunk.ogg";
    ov_format *lower_format = ov_format_open(fname, OV_WRITE);
    testrun(0 != lower_format);

    ov_format *ogg = ov_format_as(lower_format, "ogg", &options, 0);

    write_chunk_to(ogg, "Eins zwei drei vier...\n");
    write_chunk_to(ogg, "Valgame dios!\n");
    char const *chunk1 =
        "Tosten Sie den Toast bitte nicht ganz durch."
        "er gaehrt gern gut und grummelig. Das ist seine Bestimmung."
        "Des Toasts Schicksal ist der Verzehr desselben. Daher "
        "sollte er"
        "stets mit Genuss genug Geschehen ueber sich erGehen lassen."
        "Falls der Sinn dieser Zeilen sich nicht unmittelbar "
        "erschliesst -"
        "Sie sind nicht der einzige. Vielleicht waren "
        "Betaeubungsmittel"
        "im Spiel?\n";

    char const *chunk2 = "1\n"
                         "Allen Edeln   gebiet ich Andacht,\n"
                         "\n"
                         "Hohen und Niedern   von Heimdalls Geschlecht;\n"
                         "Ich will Walvaters   Wirken künden,\n"
                         "Die ältesten Sagen,   der ich mich entsinne.\n"
                         "\n"
                         "2\n"
                         "Riesen acht ich   die Urgebornen,\n"
                         "\n"
                         "Die mich vor Zeiten   erzogen haben.\n"
                         "Neun Welten kenn ich,   neun Äste weiß ich\n"
                         "An dem starken Stamm15   im Staub der Erde.\n"
                         "\n"
                         "3\n"
                         "Einst war das Alter,   da Ymir4 lebte:\n"
                         "\n"
                         "Da war nicht Sand nicht See,   nicht salzge Wellen,\n"
                         "Nicht Erde fand sich   noch Überhimmel,\n"
                         "Gähnender Abgrund   und Gras nirgend.\n"
                         "\n"
                         "4\n"
                         "Bis Börs Söhne8   die Bälle erhuben,\n"
                         "\n"
                         "Sie die das mächtige   Midgard schufen.\n"
                         "Die Sonne von Süden   schien auf die Felsen\n"
                         "Und dem Grund entgrünte   grüner Lauch.\n"
                         "\n"
                         "5\n";

    char const *chunk3 = "Die Sonne von Süden,   des Mondes Gesellin,\n"
                         "\n"
                         "Hielt mit der rechten Hand   die Himmelrosse.\n"
                         "Sonne wuste nicht   wo sie Sitz hätte,\n"
                         "Mond wuste nicht   was er Macht hätte,\n"
                         "Die Sterne wusten nicht   wo sie Stätte hatten.\n"
                         "[4]\n"
                         "6\n"
                         "Da14 gingen die Berather   zu den Richterstühlen,\n"
                         "\n"
                         "Hochheilge Götter   hielten Rath.\n"
                         "Der Nacht und dem Neumond   gaben sie Namen,\n"
                         "Hießen Morgen   und Mitte des Tags,\n"
                         "Under und Abend,   die Zeiten zu ordnen.\n"
                         "\n"
                         "7\n"
                         "Die Asen einten sich   auf dem Idafelde,\n"
                         "\n"
                         "Hof und Heiligtum   hoch sich zu wölben.14\n"
                         "(Übten die Kräfte   Alles versuchend,)\n"
                         "Erbauten Essen   und schmiedeten Erz,\n"
                         "Schufen Zangen   und schön Gezäh.[WS 1]\n"
                         "\n"
                         "8\n"
                         "Sie warfen im Hofe   heiter mit Würfeln\n"
                         "\n"
                         "Und darbten goldener   Dinge noch nicht.\n"
                         "Bis drei der Thursen-   töchter kamen\n"
                         "Reich an Macht,   aus Riesenheim.14\n"
                         "\n"
                         "9\n"
                         "Da gingen die Berather   zu den Richterstühlen,\n"
                         "\n"
                         "Hochheilge Götter   hielten Rath,\n"
                         "Wer schaffen sollte   der Zwerge Geschlecht\n"
                         "Aus Brimirs Blut   und blauen Gliedern.\n"
                         "\n"
                         "10\n"
                         "Da ward Modsognir   der mächtigste\n"
                         "\n"
                         "Dieser Zwerge   und Durin nach ihm.\n"
                         "Noch manche machten sie   menschengleich\n"
                         "Der Zwerge von Erde,   wie Durin angab.\n"
                         "\n"
                         "11\n"
                         "Nyi und Nidi,   Nordri und Sudri,\n"
                         "\n"
                         "Austri und Westri,   Althiofr, Dwalin,\n"
                         "Nar und Nain,   Nipingr, Dain,\n"
                         "Bifur, Bafur,   Bömbur, Nori;\n"
                         "Ann und Anarr,   Ai, Miödwitnir.\n"
                         "\n"
                         "12\n"
                         "Weigr, Gandalfr,   Windalfr, Thrain,\n"
                         "\n"
                         "Theckr und Thorin,   Thror, Witr und Litr,\n"
                         "Nar und Nyradr;   nun sind diese Zwerge,\n"
                         "Regin und Raswidr,   richtig aufgezählt.\n"
                         "[5]\n"
                         "13\n"
                         "Fili, Kili,   Fundin, Nali,\n"
                         "\n"
                         "Hepti, Wili,   Hannar und Swior,\n"
                         "Billingr, Bruni,   Bildr, Buri,\n"
                         "Frar, Hornbori,   Frägr und Loni,\n"
                         "Aurwangr, Jari,   Eikinskjaldi.\n"
                         "\n"
                         "14\n"
                         "Zeit ists, die Zwerge   von Dwalins Zunft\n"
                         "\n"
                         "Den Leuten zu leiten   bis Lofar hinauf,\n"
                         "Die aus Gestein   und Klüften strebten\n"
                         "Von Aurwangs Tiefen   zum Erdenfeld.\n"
                         "\n"
                         "15\n"
                         "Da war Draupnir   und Dolgthrasir,\n"
                         "\n"
                         "Har, Haugspori,   Hläwangr, Gloi,\n"
                         "Skirwir, Wirwir,   Skafidr, Ai,\n"
                         "Alfr und Yngwi,   Eikinskjaldi.\n"
                         "\n";

    char const *chunk4 =
        "16\n"
        "Fialar und Frosti,   Finnar und Ginnar,\n"
        "\n"
        "Heri, Höggstari,   Hliodolfr, Moin.\n"
        "So lange Menschen   leben auf Erden,\n"
        "Wird zu Lofar hinauf   ihr Geschlecht geleitet.\n"
        "\n"
        "17\n"
        "Gingen da9 dreie   aus dieser Versammlung,\n"
        "\n"
        "Mächtige, milde   Asen zumal,\n"
        "Fanden am Ufer   unmächtig\n"
        "Ask und Embla   und ohne Bestimmung.\n"
        "\n"
        "18\n"
        "Besaßen nicht Seele,   und Sinn noch nicht,\n"
        "\n"
        "Nicht Blut noch Bewegung,   noch blühende Farbe.\n"
        "Seele gab Odhin,   Hönir gab Sinn,\n"
        "Blut gab Lodur   und blühende Farbe.\n"
        "\n"
        "19\n"
        "Eine Esche weiß ich,   heißt Yggdrasil,15. 16\n"
        "\n"
        "Den hohen Baum netzt   weißer Nebel;\n"
        "Davon kommt der Thau,   der in die Thäler fällt.\n"
        "Immergrün steht er   über Urds Brunnen.\n"
        "\n"
        "20\n"
        "Davon15 kommen Frauen,   vielwißende,\n"
        "\n"
        "Drei aus dem See   dort unterm Wipfel.\n"
        "[6]\n"
        "\n"
        "Urd heißt die eine,   die andre Werdandi:\n"
        "Sie schnitten Stäbe;   Skuld hieß die dritte.\n"
        "Sie legten Looße,   das Leben bestimmten sie\n"
        "Den Geschlechtern der Menschen,   das Schicksal "
        "verkündend.\n"
        "\n"
        "21\n"
        "Allein saß sie außen,   da der Alte kam,\n"
        "\n"
        "Der grübelnde Ase,   und ihr ins Auge sah.\n"
        "Warum fragt ihr mich?   was erforscht ihr mich?\n"
        "Alles weiß ich, Odhin,   wo du dein Auge bargst:\n"
        "\n"
        "22\n"
        "In der vielbekannten   Quelle Mimirs.\n"
        "\n"
        "Meth trinkt Mimir   allmorgentlich\n"
        "Aus Walvaters Pfand!   wißt ihr was das bedeutet?15\n"
        "\n"
        "23\n"
        "Ihr gab Heervater   Halsband und Ringe\n"
        "\n"
        "Für goldene Sprüche   und spähenden Sinn.\n"
        "Denn weit und breit sah sie   über die Welten all.\n"
        "\n"
        "24\n"
        "Ich sah Walküren36   weither kommen,\n"
        "\n"
        "Bereit zu reiten   zum Rath der Götter.\n"
        "Skuld hielt den Schild,   Skögul war die andre,\n"
        "Gunn, Hilde, Göndul   und Geirskögul.\n"
        "Hier nun habt ihr   Herians Mädchen,\n"
        "Die als Walküren   die Welt durchreiten.\n"
        "\n"
        "25\n"
        "Da wurde Mord   in der Welt zuerst,\n"
        "\n"
        "Da sie mit Geeren   Gulweig (die Goldkraft) stießen,\n"
        "In des Hohen Halle   die helle brannten.\n"
        "Dreimal verbrannt   ist sie dreimal geboren,\n"
        "Oft, unselten,   doch ist sie am Leben.\n"
        "\n"
        "26\n"
        "Heid hieß man sie   wohin sie kam,\n"
        "\n"
        "Wohlredende Wala   zähmte sie Wölfe.\n"
        "Sudkunst konnte sie,   Seelenheil raubte sie,\n"
        "Übler Leute   Liebling allezeit.\n"
        "\n"
        "27\n"
        "Da42 gingen die Berather   zu den Richterstühlen,\n"
        "\n"
        "Hochheilge Götter   hielten Rath,\n"
        "[7]\n"
        "\n"
        "Ob die Asen sollten   Untreue strafen,\n"
        "Oder alle Götter   Sühnopfer empfahn.\n"
        "\n"
        "28\n"
        "Gebrochen war   der Burgwall den Asen,\n"
        "\n"
        "Schlachtkundge Wanen   stampften das Feld.\n"
        "Odhin schleuderte   über das Volk den Spieß:\n"
        "Da wurde Mord   in der Welt zuerst.\n"
        "\n"
        "29\n"
        "Da gingen die Berather   zu den Richterstühlen,\n"
        "\n"
        "Hochheilge Götter   hielten Rath,\n"
        "Wer mit Frevel hätte   die Luft erfüllt,\n"
        "Oder dem Riesenvolk   Odhurs Braut gegeben?\n"
        "\n"
        "30\n"
        "Von Zorn bezwungen   zögerte Thôr nicht,\n"
        "\n"
        "Er säumt selten   wo er Solches vernimmt:\n"
        "Da schwanden die Eide,   Wort und Schwüre,\n"
        "Alle festen Verträge   jüngst trefflich erdacht.\n"
        "\n"
        "31\n"
        "Ich weiß Heimdalls27   Horn verborgen\n"
        "\n"
        "Unter dem himmelhohen   heiligen Baum.\n"
        "Einen Strom seh ich stürzen   mit starkem Fall\n"
        "Aus Walvaters Pfand:   wißt ihr was das bedeutet?15\n"
        "\n"
        "32\n"
        "Östlich saß die Alte   im Eisengebüsch\n"
        "\n"
        "Und fütterte dort   Fenrirs Geschlecht.\n"
        "Von ihnen allen   wird eins das schlimmste:\n"
        "Des Mondes Mörder   übermenschlicher Gestalt.12\n"
        "\n"
        "33\n"
        "Ihn mästet das Mark   gefällter Männer,\n"
        "\n"
        "Der Seligen Saal   besudelt das Blut.\n"
        "Der Sonne Schein dunkelt   in kommenden Sommern,\n"
        "Alle Wetter wüthen:   wißt ihr was das bedeutet?\n"
        "\n"
        "34\n"
        "Da saß am Hügel   und schlug die Harfe\n"
        "\n"
        "Der Riesin Hüter,   der heitre Egdir.\n"
        "Vor ihm sang   im Vogelwalde\n"
        "Der hochrothe Hahn,   geheißen Fialar.\n"
        "[8]\n"
        "35\n"
        "Der schwarzrothe Hahn   in den Sälen Hels.\n"
        "\n"
        "36\n"
        "Ich sah dem Baldur,49   dem blühenden Opfer,\n"
        "\n"
        "Odhins Sohne,   Unheil drohen.\n"
        "Gewachsen war   über die Wiesen hoch\n"
        "Der zarte, zierliche   Zweig der Mistel.\n"
        "\n"
        "37\n"
        "Von der Mistel kam,   so dauchte mich\n"
        "\n"
        "Häßlicher Harm,   da Hödur schoß.\n"
        "(Baldurs Bruder   war kaum geboren,\n"
        "Als einnächtig Odhins   Erbe zum Kampf ging.30. 53\n"
        "\n"
        "Die Hände nicht wusch er,   das Haar nicht kämmt’ er,\n"
        "Eh er zum Bühle trug   Baldurs Tödter.)\n"
        "Doch Frigg beklagte   in Fensal dort\n"
        "Walhalls Verlust:   wißt ihr was das bedeutet?\n"
        "\n"
        "38\n"
        "In Ketten lag   im Quellenwalde\n"
        "\n"
        "In Unholdgestalt   der arge Loki.\n"
        "Da sitzt auch Sigyn   unsanfter Geberde,\n"
        "Des Gatten waise:   wißt ihr was das bedeutet?50\n"
        "\n"
        "39\n"
        "Gewoben weiß da   Wala Todesbande,\n"
        "\n"
        "Und fest geflochten   die Feßel aus Därmen.\n"
        "Viel weiß der Weise,   weit seh ich voraus\n"
        "Der Welt Untergang,   der Asen Fall.34\n"
        "Grässlich heult Garm[WS 2] 22   vor der Gnupahöhle,\n"
        "Die Feßel bricht   und Freki rennt.\n"
        "\n"
        "40\n"
        "Ein Strom wälzt ostwärts   durch Eiterthäler\n"
        "\n"
        "Schlamm und Schwerter,   der Slidur4 heißt.\n"
        "\n"
        "41\n"
        "Nördlich stand   an den Nidabergen\n"
        "\n"
        "Ein Saal aus Gold   für Sindris Geschlecht.\n"
        "Ein andrer stand   auf Okolnir\n"
        "Des Riesen Biersaal,   Brimir genannt.52\n"
        "[9]\n"
        "42\n"
        "Einen Saal seh ich,   der Sonne fern\n"
        "\n"
        "In Nastrand,52[WS 3] die Thüren   sind nordwärts gekehrt.\n"
        "Gifttropfen fallen   durch die Fenster nieder;\n"
        "Mit Schlangenrücken   ist der Saal gedeckt.\n"
        "\n"
        "43\n"
        "Im starrenden Strome   stehn da und waten\n"
        "\n"
        "Meuchelmörder   und Meineidige\n"
        "(Und die Andrer Liebsten   ins Ohr geraunt).\n"
        "Da saugt Nidhöggr   die entseelten Leiber,\n"
        "Der Menschenwürger:   wißt ihr was das bedeutet?\n"
        "\n"
        "44\n"
        "Viel weiß der Weise,   sieht weit voraus\n"
        "\n"
        "Der Welt Untergang,   der Asen Fall.\n"
        "\n"
        "45\n"
        "Brüder befehden sich   und fällen einander,\n"
        "\n"
        "Geschwister sieht man   die Sippe brechen.\n"
        "Der Grund erdröhnt,   üble Disen fliegen;\n"
        "Der Eine schont   des Andern nicht mehr.\n"
        "\n"
        "46\n"
        "Unerhörtes eräugnet sich,   großer Ehbruch.\n"
        "\n"
        "Beilalter, Schwertalter,   wo Schilde krachen,\n"
        "Windzeit, Wolfszeit   eh die Welt zerstürzt.\n"
        "\n"
        "47\n"
        "Mimirs Söhne spielen,   der Mittelstamm entzündet sich\n"
        "\n"
        "Beim gellenden Ruf   des Giallarhorns.\n"
        "Ins erhobne Horn   bläst Heimdall laut,\n"
        "Odhin murmelt   mit Mimirs Haupt.\n"
        "\n"
        "48\n"
        "Yggdrasil zittert,   die Esche, doch steht sie,\n"
        "\n"
        "Es rauscht der alte Baum,   da der Riese frei wird.\n"
        "(Sie bangen alle   in den Banden Hels\n"
        "Bevor sie Surturs4   Flamme verschlingt.)\n"
        "Grässlich heult Garm   vor der Gnupahöhle,\n"
        "Die Feßel bricht   und Freki rennt.\n"
        "\n"
        "49\n"
        "Hrym51 fährt von Osten   und hebt den Schild,\n"
        "\n"
        "Jörmungandr wälzt sich   im Jötunmuthe.\n"
        "Der Wurm schlägt die Flut,   der Adler facht,\n"
        "Leichen zerreißt er;   los wird Naglfar.\n"
        "[10]\n"
        "50\n"
        "Der Kiel fährt von Osten,   da kommen Muspels Söhne\n"
        "\n"
        "Über die See gesegelt;   sie steuert Loki.\n"
        "Des Unthiers Abkunft   ist all mit dem Wolf;\n"
        "Auch Bileists Bruder   ist ihm verbündet.\n"
        "\n"
        "51\n"
        "Surtur4. 51 fährt von Süden   mit flammendem Schwert,\n"
        "\n"
        "Von seiner Klinge scheint   die Sonne der Götter.\n"
        "Steinberge stürzen,   Riesinnen straucheln,\n"
        "Zu Hel fahren Helden,   der Himmel klafft.\n"
        "\n"
        "52\n"
        "Was ist mit den Asen?   was ist mit den Alfen?\n"
        "\n"
        "All Jötunheim ächzt,   die Asen versammeln sich.\n"
        "Die Zwerge stöhnen   vor steinernen Thüren,\n"
        "Der Bergwege Weiser:   wißt ihr was das bedeutet?\n"
        "\n"
        "53\n"
        "Da hebt sich Hlins35   anderer Harm,\n"
        "\n"
        "Da Odin eilt   zum Angriff des Wolfs.\n"
        "Belis Mörder35   mißt sich mit Surtur;\n"
        "Schon fällt Friggs   einzige Freude.\n"
        "\n"
        "54\n"
        "Nicht säumt Siegvaters   erhabner Sohn\n"
        "\n"
        "Mit dem Leichenwolf,   Widar, zu fechten:\n"
        "Er stößt dem Hwedrungssohn   den Stahl ins Herz\n"
        "Durch gähnenden Rachen:   so rächt er den Vater.\n"
        "\n"
        "55\n"
        "Da kommt geschritten   Hlodyns schöner Erbe,\n"
        "\n"
        "Wider den Wurm   wendet sich Odins Sohn.\n"
        "Muthig trifft ihn   Midgards Segner.\n"
        "Doch fährt neun Fuß weit   Fiörgyns Sohn\n"
        "Weg von der Natter,   die nichts erschreckte.\n"
        "Alle Wesen müßen   die Weltstatt räumen.\n"
        "\n"
        "56\n"
        "Schwarz wird die Sonne,   die Erde sinkt ins Meer,\n"
        "\n"
        "Vom Himmel schwinden   die heitern Sterne.\n"
        "Glutwirbel umwühlen   den allnährenden Weltbaum,\n"
        "Die heiße Lohe   beleckt den Himmel.\n"
        "\n"
        "57\n"
        "Da33 seh ich auftauchen   zum andernmale\n"
        "\n"
        "Aus dem Waßer die Erde   und wieder grünen.\n"
        "[11]\n"
        "\n"
        "Die Fluten fallen,   darüber fliegt der Aar,\n"
        "Der auf dem Felsen   nach Fischen weidet.\n"
        "\n"
        "58\n"
        "Die Asen einen sich   auf dem Idafelde,\n"
        "\n"
        "Über den Weltumspanner   zu sprechen, den großen.\n"
        "Uralter Sprüche   sind sie da eingedenk,\n"
        "Von Fimbultyr   gefundner Runen.\n"
        "\n"
        "59\n"
        "Da werden sich wieder   die wundersamen\n"
        "\n"
        "Goldenen Bälle   im Grase finden,\n"
        "Die in Urzeiten   die Asen hatten,\n"
        "Der Fürst der Götter   und Fiölnirs20 Geschlecht.\n"
        "\n"
        "60\n"
        "Da werden unbesät   die Äcker tragen,\n"
        "\n"
        "Alles Böse beßert sich,   Baldur kehrt wieder.\n"
        "In Heervaters Himmel   wohnen Hödur und Baldur,\n"
        "Die walweisen Götter.   Wißt ihr was das bedeutet?\n"
        "\n"
        "61\n"
        "Da kann Hönir selbst   sein Looß sich kiesen,\n"
        "\n"
        "Und beider Brüder   Söhne bebauen\n"
        "Das weite Windheim.   Wißt ihr was das bedeutet?\n"
        "\n"
        "62\n"
        "Einen Saal seh ich   heller als die Sonne,\n"
        "\n"
        "Mit Gold bedeckt   auf Gimils Höhn:3. 17. 52\n"
        "Da werden bewährte   Leute wohnen\n"
        "Und ohne Ende   der Ehren genießen.\n"
        "\n"
        "63\n"
        "Da reitet der Mächtige   zum Rath der Götter,\n"
        "\n"
        "Der Starke von Oben,   der Alles steuert.\n"
        "Den Streit entscheidet er,   schlichtet Zwiste,\n"
        "Und ordnet ewige   Satzungen an.\n"
        "\n"
        "64\n"
        "Nun kommt der dunkle   Drache geflogen,\n"
        "\n"
        "Die Natter hernieder   aus Nidafelsen.\n"
        "Das Feld überfliegend   trägt er auf den Flügeln\n"
        "Nidhöggurs Leichen — und nieder senkt er sich.";

    write_chunk_to(ogg, chunk1);
    write_chunk_to(ogg, chunk2);
    write_chunk_to(ogg, chunk3);
    write_chunk_to(ogg, chunk4);

    ogg = ov_format_close(ogg);

    unlink(fname);

    uint8_t mem[100 * (100 + 2 * 200 + 400)] = {0};

    lower_format = ov_format_from_memory(mem, sizeof(mem), OV_WRITE);
    // lower_format = ov_format_open("/tmp/oggout2.ogg", OV_WRITE);
    testrun(0 != lower_format);

    ogg = ov_format_as(lower_format, "ogg", &options, 0);

    char const *c100 =
        "1111111111111111111111111111111111111111111111111111111111111111111111"
        "111111111111111111111111111111";

    char const *c200 =
        "......................................................................"
        ".............................."
        "......................................................................"
        "..............................";

    char const *c400 =
        "4444444444444444444444444444444444444444444444444444444444444444444444"
        "444444444444444444444444444444"
        "4444444444444444444444444444444444444444444444444444444444444444444444"
        "444444444444444444444444444444"
        "4444444444444444444444444444444444444444444444444444444444444444444444"
        "444444444444444444444444444444"
        "4444444444444444444444444444444444444444444444444444444444444444444444"
        "444444444444444444444444444444";

    testrun(sizeof(mem) >=
            60 * (strlen(c100) + strlen(c200) + strlen(c400) + strlen(c200)));

    write_chunk_to(ogg, "Thats the Beginning");

    for (size_t i = 0; i < 60; i++) {

        write_chunk_to(ogg, c100);
        write_chunk_to(ogg, c200);
        write_chunk_to(ogg, c400);
        write_chunk_to(ogg, c200);
    }

    write_chunk_to(ogg, "Thats the End");

    uint8_t *end_ptr = 0;
    ov_format_attach_end_ptr_tracker(ogg, &end_ptr);

    // Check that only the first page has 'begin of stream' flag set

    // Check that all but the last page have neither 'begin' nor 'end of stream'
    // flags set

    ogg = ov_format_close(ogg);
    testrun(0 == ogg);

    testrun(check_ogg_integrity(mem, end_ptr - mem));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static uint32_t crc32_ogg_manual(uint8_t const *data, size_t len) {

    uint32_t crc = 0;
    uint32_t d = 0;

    for (size_t i = 0; i < len; ++i) {

        d = data[i];
        crc ^= d << 24;
        for (size_t k = 0; k < 8; ++k) {

            if (crc & 0x80000000) {

                crc = (crc << 1) ^ 0x104c11db7;

            } else {

                crc = crc << 1;
            }
        }
    }

    return crc;
}

/*----------------------------------------------------------------------------*/

int test_crc_ogg(void) {

    uint8_t const page0[] = {
        0x4f, 0x67, 0x67, 0x53, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0xf0, 0x8b, 0xe9, 0x63, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x01, 0x13, 0x4f, 0x70, 0x75, 0x73, 0x48, 0x65, 0x61, 0x64,
        0x01, 0x02, 0x38, 0x01, 0x80, 0xbb, 0x00, 0x00, 0x00, 0x00, 0x00};

    uint8_t *page0_copy = calloc(1, sizeof(page0));

    memcpy(page0_copy, &page0, sizeof(page0));

    // get original checksum

    uint32_t original_checksum = page0[OFFSET_CRC32 + 0];
    original_checksum <<= 8;
    original_checksum += page0[OFFSET_CRC32 + 1];
    original_checksum <<= 8;
    original_checksum += page0[OFFSET_CRC32 + 2];
    original_checksum <<= 8;
    original_checksum += page0[OFFSET_CRC32 + 3];

    uint32_t correct_checksum = 0x1082e2fb;

    fprintf(stderr,
            "Original checksum: %" PRIu32 "   Manual: %" PRIu32
            "   Calculated checksum: %" PRIu32
            "   Manually calculated checksum: %" PRIu32 "\n",
            original_checksum, correct_checksum,
            ov_crc32_ogg(0, page0_copy, sizeof(page0)),
            crc32_ogg_manual(page0, sizeof(page0)));

    testrun(correct_checksum == crc32_ogg_manual(page0, sizeof(page0)));
    testrun(correct_checksum == ov_crc32_ogg(0, page0_copy, sizeof(page0)));

    ov_free(page0_copy);

    // Now check whether the checksum in the ogg format changes if the
    // payload changes

    ov_format_ogg_install(0);

    ov_format_ogg_options options = {

        .chunk_length_ms = 20,
        .samplerate_hz = 48000,

    };

    uint8_t mem[1000] = {0};

    ov_format *memformat = ov_format_from_memory(mem, sizeof(mem), OV_WRITE);
    testrun(0 != memformat);

    ov_format *ogg = ov_format_as(memformat, "ogg", &options, 0);
    testrun(0 != ogg);

    write_chunk_to(ogg, "Eins zwei drei vier...\n");

    ov_format_close(ogg);

    uint32_t crc1 = decode_32(mem + 22);

    memset(mem, 0, sizeof(mem));

    memformat = ov_format_from_memory(mem, sizeof(mem), OV_WRITE);
    testrun(0 != memformat);

    ogg = ov_format_as(memformat, "ogg", &options, 0);
    testrun(0 != ogg);

    write_chunk_to(ogg, "Eins zwoh drei vier...\n");

    ov_format_close(ogg);

    uint32_t crc2 = decode_32(mem + 22);

    // Now we got 2 oggs in mem1 and mem2 with slightly different payload.
    // The CRCs should not equal...

    testrun(crc1 != crc2);

    // The first page should contain the 'begin of stream' flag
    testrun(0x02 == (0x02 & mem[5]));

    // Check that the header is taken into account when calculating the
    // CRC checksum.
    // We will create the same ogg chunk again, with the exception of
    // the stream serial changed.
    memset(mem, 0, sizeof(mem));

    memformat = ov_format_from_memory(mem, sizeof(mem), OV_WRITE);
    testrun(0 != memformat);

    options.stream_serial = 12;

    ogg = ov_format_as(memformat, "ogg", &options, 0);
    testrun(0 != ogg);

    write_chunk_to(ogg, "Eins zwei drei vier...\n");

    ov_format_close(ogg);

    crc2 = decode_32(mem + 22);

    // Now we got 2 oggs in mem1 and mem2 with slightly different payload.
    // The CRCs should not equal...
    testrun(crc1 != crc2);

    // The first page should contain the 'begin of stream' flag
    testrun(0x02 == (0x02 & mem[5]));

    // The last page should contain the 'end of stream' flag

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool next_chunk_is(ov_format *format, char const *ref) {

    ov_buffer *chunkbuf = ov_format_payload_read_chunk(format, 1);

    if (0 == chunkbuf) {

        testrun_log_error("Could not read another chunk from Ogg");
        return false;

    } else {

        char const *read_str = (char const *)ov_buffer_data(chunkbuf);
        fprintf(stderr, "Expect '%s' - got '%s'\n", ov_string_sanitize(ref),
                ov_string_sanitize(read_str));
        bool ok = (0 == strcmp(ref, read_str));
        chunkbuf = ov_buffer_free(chunkbuf);
        return ok;
    }
}

/*----------------------------------------------------------------------------*/

int test_impl_next_chunk(void) {

    char const *chunk1 = "Abra cadabra";
    char const *chunk2 = "alpha beta gamma delta";
    char const *chunk3 = "Karacho, mit. Was soll das bedeuten?";

    char const *chunk_256 =
        "123456789 123456789 123456789 123456789 123456789 123456789 123456789 "
        "123456789 1234567890 1234567890"
        "123456789 123456789 123456789 123456789 123456789 123456789 123456789 "
        "123456789 1234567890 1234567890"
        "123456789 123456789 123456789 123456789 123456789 fuenfS";

    ov_format_ogg_options opts = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
    };

    char const *fname = "/tmp/test_impl_next_chunk.ogg";
    ov_format *ogg =
        ov_format_as(ov_format_open(fname, OV_WRITE), "ogg", &opts, 0);

    fprintf(stderr, "Using %s as temporary file\n", fname);

    write_chunk_to(ogg, chunk1);
    write_chunk_to(ogg, chunk2);
    write_chunk_to(ogg, chunk3);
    write_chunk_to(ogg, chunk1);
    write_chunk_to(ogg, chunk2);
    write_chunk_to(ogg, chunk1);
    write_chunk_to(ogg, chunk3);
    write_chunk_to(ogg, chunk_256);

    ogg = ov_format_close(ogg);
    testrun(0 == ogg);

    // Now try to read back all the chunks in correct order...

    ogg = ov_format_as(ov_format_open(fname, OV_READ), "ogg", &opts, 0);

    testrun(next_chunk_is(ogg, chunk1));
    testrun(next_chunk_is(ogg, chunk2));
    testrun(next_chunk_is(ogg, chunk3));
    testrun(next_chunk_is(ogg, chunk1));
    testrun(next_chunk_is(ogg, chunk2));
    testrun(next_chunk_is(ogg, chunk1));
    testrun(next_chunk_is(ogg, chunk3));
    testrun(next_chunk_is(ogg, chunk_256));

    ogg = ov_format_close(ogg);
    unlink(fname);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ogg_new_stream(void) {

    ov_format *ogg_data = ov_format_from_memory(0, 64, OV_WRITE);
    testrun(0 != ogg_data);

    ov_format *ogg = ov_format_as(ogg_data, "ogg", 0, 0);
    testrun(0 != ogg);

    testrun(!ov_format_ogg_new_stream(0, 0));
    testrun(ov_format_ogg_new_stream(ogg, 0));
    testrun(ov_format_ogg_new_stream(ogg, 20));

    ogg = ov_format_close(ogg);
    testrun(0 == ogg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_format_ogg_select_stream(void) {

    testrun(!ov_format_ogg_select_stream(0, 0));
    testrun(!ov_format_ogg_select_stream(0, 12));

    char const *chunk1 = "Abra cadabra";
    char const *chunk2 = "alpha beta gamma delta";
    char const *chunk3 = "Karacho, mit. Was soll das bedeuten?";

    char const *chunk_256 =
        "123456789 123456789 123456789 123456789 123456789 123456789 123456789 "
        "123456789 1234567890 1234567890"
        "123456789 123456789 123456789 123456789 123456789 123456789 123456789 "
        "123456789 1234567890 1234567890"
        "123456789 123456789 123456789 123456789 123456789 fuenfS";

    // Create a file with 2 distinct streams

    char const *fname = "/tmp/test_ov_format_ogg_select_stream.ogg";
    // Stream serial should be set to 0
    ov_format *ogg = ov_format_as(ov_format_open(fname, OV_WRITE), "ogg", 0, 0);
    testrun(0 != ogg);

    write_chunk_to(ogg, chunk1);
    write_chunk_to(ogg, chunk2);
    write_chunk_to(ogg, chunk1);
    write_chunk_to(ogg, chunk2);
    write_chunk_to(ogg, chunk1);

    testrun(ov_format_ogg_new_stream(ogg, 132));

    write_chunk_to(ogg, chunk3);
    write_chunk_to(ogg, chunk2);
    write_chunk_to(ogg, chunk3);
    write_chunk_to(ogg, chunk2);

    // Force new page for same stream...
    for (size_t i = 0; i < 0x100; ++i) {
        write_chunk_to(ogg, chunk_256);
    }

    testrun(ov_format_ogg_new_stream(ogg, 256));

    write_chunk_to(ogg, chunk_256);

    ogg = ov_format_close(ogg);
    testrun(0 == ogg);

    // Read back
    ogg = ov_format_as(ov_format_open(fname, OV_READ), "ogg", 0, 0);
    testrun(0 != ogg);

    // Try to read back stream 0

    testrun(next_chunk_is(ogg, chunk1));
    testrun(next_chunk_is(ogg, chunk2));
    testrun(next_chunk_is(ogg, chunk1));
    testrun(next_chunk_is(ogg, chunk2));
    testrun(next_chunk_is(ogg, chunk1));

    // No more
    testrun(0 == ov_format_payload_read_chunk(ogg, 1));

    ogg = ov_format_close(ogg);
    testrun(0 == ogg);

    // Try to read back stream 132

    ogg = ov_format_as(ov_format_open(fname, OV_READ), "ogg", 0, 0);
    testrun(0 != ogg);

    testrun(ov_format_ogg_select_stream(ogg, 132));

    testrun(next_chunk_is(ogg, chunk3));
    testrun(next_chunk_is(ogg, chunk2));
    testrun(next_chunk_is(ogg, chunk3));
    testrun(next_chunk_is(ogg, chunk2));

    for (size_t i = 0; i < 0x100; ++i) {
        if (!next_chunk_is(ogg, chunk_256)) {
            fprintf(stderr, "failed at %zu\n", i);
            testrun(0);
        }
    }

    testrun(0 == ov_format_payload_read_chunk(ogg, 1));

    ogg = ov_format_close(ogg);
    testrun(0 == ogg);

    // Try to read back stream 256
    // Use options to select our stream

    ov_format_ogg_options opts = {
        .stream_serial = 256,
    };

    ogg = ov_format_as(ov_format_open(fname, OV_READ), "ogg", &opts, 0);
    testrun(0 != ogg);

    testrun(next_chunk_is(ogg, chunk_256));

    testrun(0 == ov_format_payload_read_chunk(ogg, 1));

    ogg = ov_format_close(ogg);
    testrun(0 == ogg);

    unlink(fname);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int tear_down(void) {

    ov_format_registry_clear(0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Chunks written as an OGG stream into memory. A new page is started
 * behind each chunk for a `pages` which has 'p' at the index of the chunk,
 * two of them for 'P'.
 *
 * @param first_page_octets receives the length of all before the second
 * page
 */
static ov_buffer *ogg_stream(uint32_t serial, char const **chunks,
                             char const *pages, size_t *first_page_octets) {

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = serial,
    };

    ov_format *mem = ov_format_from_memory(0, 128, OV_WRITE);
    ov_format *ogg = ov_format_as(mem, "ogg", &options, 0);

    if (0 == ogg)
        return 0;

    size_t num_pages = strlen(pages);

    for (size_t i = 0; 0 != chunks[i]; ++i) {

        ov_buffer chunk = {
            .start = (uint8_t *)chunks[i],
            .length = strlen(chunks[i]),
        };

        if ((ssize_t)chunk.length != ov_format_payload_write_chunk(ogg, &chunk))
            return 0;

        if ((i < num_pages) && (' ' != pages[i])) {

            if (!ov_format_ogg_new_page(ogg, 960 * (i + 1)))
                return 0;

            if ((0 != first_page_octets) && (0 == *first_page_octets))
                *first_page_octets = ov_format_get_memory(mem).length;

            if (('P' == pages[i]) &&
                (!ov_format_ogg_new_page(ogg, 960 * (i + 1))))
                return 0;
        }
    }

    // the last page is written when the format is closed
    ogg = ov_format_close_non_recursive(ogg);

    ov_buffer written = ov_format_get_memory(mem);

    ov_buffer *stream = ov_buffer_create(written.length);
    memcpy(stream->start, written.start, written.length);
    stream->length = written.length;

    mem = ov_format_close(mem);

    return stream;
}

/*----------------------------------------------------------------------------*/

static bool chunk_read_is(ov_format *ogg, char const *expected) {

    ov_buffer *chunk = ov_format_payload_read_chunk(ogg, 0);

    bool ok = false;

    if (0 == expected) {

        ok = (0 == chunk);

    } else {

        ok = (0 != chunk) && (strlen(expected) == chunk->length) &&
             (0 == memcmp(expected, chunk->start, chunk->length));
    }

    chunk = ov_buffer_free(chunk);

    return ok;
}

/*----------------------------------------------------------------------------*/

static int check_chunk_boundaries_and_streams(void) {

    testrun(ov_format_ogg_install(0));

    /* A chunk of 255 octets: all 255 are returned, and a segment of 0
     * octets behind it keeps it apart from the next one. */

    // no serial number: the stream of the first page is read
    ov_format_ogg_options first_stream = {0};

    char full_segment[256] = {0};
    memset(full_segment, 'a', 255);

    char two_segments[511] = {0};
    memset(two_segments, 'b', 510);

    char const *chunks[] = {full_segment, "next", two_segments, "last", 0};

    ov_buffer *stream = ogg_stream(1, chunks, "", 0);
    testrun(0 != stream);

    ov_format *ogg = ov_format_as(
        ov_format_from_memory(stream->start, stream->length, OV_READ), "ogg",
        &first_stream, 0);
    testrun(0 != ogg);

    testrun(chunk_read_is(ogg, full_segment));
    testrun(chunk_read_is(ogg, "next"));
    testrun(chunk_read_is(ogg, two_segments));

    /* The content of the page which was read last, for an OGG format
     * (nothing for any other). */

    ov_buffer page = ov_format_ogg_read_page(ogg);
    testrun(0 != page.start);
    testrun(255 + 4 + 510 + 4 == page.length);
    testrun('a' == page.start[0]);

    testrun(chunk_read_is(ogg, "last"));
    testrun(chunk_read_is(ogg, 0));

    ogg = ov_format_close(ogg);
    stream = ov_buffer_free(stream);

    ov_format *mem =
        ov_format_from_memory((uint8_t *)full_segment, 255, OV_READ);
    page = ov_format_ogg_read_page(mem);
    testrun(0 == page.start);
    mem = ov_format_close(mem);

    /* Pages of another stream between the pages of the stream which is
     * read: their content is no content of that stream. */

    char const *primary_chunks[] = {"first", "second", 0};
    char const *other_chunks[] = {"other", 0};

    size_t first_page_octets = 0;

    ov_buffer *primary = ogg_stream(1, primary_chunks, "p", &first_page_octets);
    ov_buffer *other = ogg_stream(7, other_chunks, "", 0);

    testrun(0 != primary);
    testrun(0 != other);
    testrun(0 < first_page_octets);
    testrun(first_page_octets < primary->length);

    uint8_t mixed[1024] = {0};
    size_t mixed_octets = 0;

    testrun(primary->length + other->length <= sizeof(mixed));

    memcpy(mixed, primary->start, first_page_octets);
    mixed_octets += first_page_octets;
    memcpy(mixed + mixed_octets, other->start, other->length);
    mixed_octets += other->length;
    memcpy(mixed + mixed_octets, primary->start + first_page_octets,
           primary->length - first_page_octets);
    mixed_octets += primary->length - first_page_octets;

    primary = ov_buffer_free(primary);
    other = ov_buffer_free(other);

    ogg = ov_format_as(ov_format_from_memory(mixed, mixed_octets, OV_READ),
                       "ogg", &first_stream, 0);
    testrun(0 != ogg);

    testrun(chunk_read_is(ogg, "first"));
    testrun(chunk_read_is(ogg, "second"));
    testrun(chunk_read_is(ogg, 0));

    ogg = ov_format_close(ogg);

    /* A page without content within a stream: its 0 octets are not read
     * as "all there is". */

    stream = ogg_stream(1, primary_chunks, "P", 0);
    testrun(0 != stream);

    ogg = ov_format_as(
        ov_format_from_memory(stream->start, stream->length, OV_READ), "ogg",
        &first_stream, 0);
    testrun(0 != ogg);

    testrun(chunk_read_is(ogg, "first"));
    testrun(chunk_read_is(ogg, "second"));
    testrun(chunk_read_is(ogg, 0));

    ogg = ov_format_close(ogg);
    stream = ov_buffer_free(stream);

    /* A lower layer which cannot be written to any more: the 256th segment
     * needs a new page, the full one is written then. The -1 of that was
     * "true". */

    uint8_t small[64] = {0};

    // pages of 10 s: the page is full before it holds that much
    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 3,
        .page_duration_ms = 10000,
    };

    ogg = ov_format_as(ov_format_from_memory(small, sizeof(small), OV_WRITE),
                       "ogg", &options, 0);
    testrun(0 != ogg);

    ov_buffer one = {.start = (uint8_t *)"x", .length = 1};

    for (size_t i = 0; i < 255; ++i) {
        testrun(1 == ov_format_payload_write_chunk(ogg, &one));
    }

    testrun(-1 == ov_format_payload_write_chunk(ogg, &one));

    ogg = ov_format_close(ogg);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The octets of the page at `page` */
static size_t page_octets(uint8_t const *page) {

    size_t octets = 27 + page[26];

    for (size_t i = 0; i < page[26]; ++i) {
        octets += page[27 + i];
    }

    return octets;
}

/*----------------------------------------------------------------------------*/

#define MAX_PAGES 64

typedef struct {

    size_t num;
    uint8_t const *start[MAX_PAGES];
    size_t octets[MAX_PAGES];

} pages;

static pages split_pages(ov_buffer const *stream) {

    pages p = {0};

    size_t pos = 0;

    while ((pos + 27 <= stream->length) && (p.num < MAX_PAGES)) {

        p.start[p.num] = stream->start + pos;
        p.octets[p.num] = page_octets(stream->start + pos);
        pos += p.octets[p.num];
        ++p.num;
    }

    return p;
}

/*----------------------------------------------------------------------------*/

static int64_t granule_of(uint8_t const *page) {

    return (int64_t)decode_64(page + 6);
}

/*----------------------------------------------------------------------------*/

/* A stream of pages, put together from `p`: the pages listed in `which`
 * (-1 ends the list) */
static size_t pages_join(uint8_t *out, pages const *p, int const *which) {

    size_t octets = 0;

    for (; - 1 != *which; ++which) {

        memcpy(out + octets, p->start[*which], p->octets[*which]);
        octets += p->octets[*which];
    }

    return octets;
}

/*----------------------------------------------------------------------------*/

static ov_format *read_ogg(uint8_t *mem, size_t octets,
                           ov_format_ogg_options *options) {

    return ov_format_as(ov_format_from_memory(mem, octets, OV_READ), "ogg",
                        options, 0);
}

/*----------------------------------------------------------------------------*/

static int check_first_stream_without_options(void) {

    testrun(ov_format_ogg_install(0));

    /* Without options, any serial is read, not only the default serial
     * 0x12000021 of writing, which no file of anybody else has (ov_ogg
     * passes no options) */

    char const *chunks[] = {"eins", "zwei", 0};

    ov_buffer *stream = ogg_stream(0x4711, chunks, "", 0);
    testrun(0 != stream);

    ov_format *ogg = read_ogg(stream->start, stream->length, 0);
    testrun(0 != ogg);

    testrun(chunk_read_is(ogg, "eins"));
    testrun(chunk_read_is(ogg, "zwei"));
    testrun(chunk_read_is(ogg, 0));

    ogg = ov_format_close(ogg);
    stream = ov_buffer_free(stream);

    /* Serial 0 is a serial: selected with select_stream */

    char const *chunks_5[] = {"five", 0};
    char const *chunks_0[] = {"zero", 0};

    ov_buffer *five = ogg_stream(5, chunks_5, "", 0);
    ov_buffer *zero = ogg_stream(0, chunks_0, "", 0);

    uint8_t chained[1024] = {0};
    testrun(five->length + zero->length <= sizeof(chained));

    memcpy(chained, five->start, five->length);
    memcpy(chained + five->length, zero->start, zero->length);
    size_t chained_octets = five->length + zero->length;

    five = ov_buffer_free(five);
    zero = ov_buffer_free(zero);

    ov_format_ogg_options select_0 = {.select_stream = true};

    ogg = read_ogg(chained, chained_octets, &select_0);
    testrun(0 != ogg);
    testrun(chunk_read_is(ogg, "zero"));
    testrun(chunk_read_is(ogg, 0));
    ogg = ov_format_close(ogg);

    // without the flag: the first stream
    ov_format_ogg_options first = {0};

    ogg = read_ogg(chained, chained_octets, &first);
    testrun(0 != ogg);
    testrun(chunk_read_is(ogg, "five"));
    testrun(chunk_read_is(ogg, 0));
    ogg = ov_format_close(ogg);

    /* Written without options: a random serial. Two streams written so
     * differ (a chance of 2^-32 that they do not). */

    ov_format *mem1 = ov_format_from_memory(0, 128, OV_WRITE);
    ov_format *mem2 = ov_format_from_memory(0, 128, OV_WRITE);
    ov_format *ogg1 = ov_format_as(mem1, "ogg", 0, 0);
    ov_format *ogg2 = ov_format_as(mem2, "ogg", 0, 0);

    testrun(0 < write_chunk_to(ogg1, "x"));
    testrun(0 < write_chunk_to(ogg2, "x"));

    ogg1 = ov_format_close_non_recursive(ogg1);
    ogg2 = ov_format_close_non_recursive(ogg2);

    ov_buffer written1 = ov_format_get_memory(mem1);
    ov_buffer written2 = ov_format_get_memory(mem2);

    testrun(27 < written1.length);
    testrun(27 < written2.length);
    testrun(0 != memcmp(written1.start + 14, written2.start + 14, 4));

    mem1 = ov_format_close(mem1);
    mem2 = ov_format_close(mem2);

    /* A format nothing was written to writes nothing: no empty page of
     * BOS and EOS goes to a lower layer which is still of whoever could
     * not use the format */

    ov_format *mem = ov_format_from_memory(0, 128, OV_WRITE);
    ogg = ov_format_as(mem, "ogg", 0, 0);
    testrun(0 != ogg);
    ogg = ov_format_close_non_recursive(ogg);

    testrun(0 == ov_format_get_memory(mem).length);
    mem = ov_format_close(mem);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_granule_positions(void) {

    testrun(ov_format_ogg_install(0));

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 1,
    };

    ov_format *mem = ov_format_from_memory(0, 128, OV_WRITE);
    ov_format *ogg = ov_format_as(mem, "ogg", &options, 0);
    testrun(0 != ogg);

    ov_buffer packet = {.start = (uint8_t *)"packet", .length = 6};

    // page 0: 960 samples, the position is set to 960 explicitly
    testrun(6 == ov_format_payload_write_chunk(ogg, &packet));
    testrun(ov_format_ogg_new_page(ogg, 960));

    /* page 1: -1 keeps the position, the page is written. */
    testrun(6 == ov_format_payload_write_chunk(ogg, &packet));
    testrun(ov_format_ogg_new_page(ogg, -1));

    // page 2: a packet of 100 samples
    testrun(6 == ov_format_ogg_write_packet(ogg, &packet, 100));
    testrun(ov_format_ogg_new_page(ogg, -1));

    // backwards is refused
    testrun(6 == ov_format_payload_write_chunk(ogg, &packet));
    testrun(!ov_format_ogg_new_page(ogg, 1000));

    // page 3: forwards is fine, it is counted on from there
    testrun(ov_format_ogg_new_page(ogg, 5000));

    // a packet across 3 pages: no packet ends on the first two of them
    size_t big_octets = 2 * 255 * 255 + 10;
    uint8_t *big = calloc(1, big_octets);
    ov_buffer big_packet = {.start = big, .length = big_octets};

    testrun((ssize_t)big_octets ==
            ov_format_ogg_write_packet(ogg, &big_packet, 480));

    free(big);

    ogg = ov_format_close_non_recursive(ogg);

    ov_buffer written = ov_format_get_memory(mem);
    pages p = split_pages(&written);

    testrun(7 == p.num);

    testrun(960 == granule_of(p.start[0]));

    /* ov_format_ogg_new_page() does not set the count to 0 for each page:
     * not 960 again here */
    testrun(1920 == granule_of(p.start[1]));
    testrun(2020 == granule_of(p.start[2]));
    testrun(5000 == granule_of(p.start[3]));

    // no packet ends: -1, not the position of the page before
    testrun(-1 == granule_of(p.start[4]));
    testrun(-1 == granule_of(p.start[5]));

    // the last page, which the big packet ends on
    testrun(5480 == granule_of(p.start[6]));
    testrun(0x04 == (0x04 & p.start[6][5]));

    mem = ov_format_close(mem);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_page_duration(void) {

    testrun(ov_format_ogg_install(0));

    /* A page is finished with 1 s of audio, not only with its 255 segments
     * full (5 s of 20 ms packets). */

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 1,
    };

    ov_format *mem = ov_format_from_memory(0, 128, OV_WRITE);
    ov_format *ogg = ov_format_as(mem, "ogg", &options, 0);
    testrun(0 != ogg);

    ov_buffer packet = {.start = (uint8_t *)"20ms", .length = 4};

    for (size_t i = 0; i < 49; ++i) {
        testrun(4 == ov_format_payload_write_chunk(ogg, &packet));
    }

    // not written yet
    testrun(0 == ov_format_get_memory(mem).length);

    // 1 s of audio: written
    testrun(4 == ov_format_payload_write_chunk(ogg, &packet));

    ov_buffer written = ov_format_get_memory(mem);
    testrun(27 + 50 + 50 * 4 == written.length);
    testrun(48000 == granule_of(written.start));

    for (size_t i = 0; i < 150; ++i) {
        testrun(4 == ov_format_payload_write_chunk(ogg, &packet));
    }

    ogg = ov_format_close_non_recursive(ogg);

    written = ov_format_get_memory(mem);
    pages p = split_pages(&written);

    // 4 pages of 1 s and the last one, without content
    testrun(5 == p.num);
    testrun(4 * 48000 == granule_of(p.start[3]));
    testrun(0 == p.start[4][26]);
    testrun(-1 == granule_of(p.start[4]));

    mem = ov_format_close(mem);

    // A duration of its own: pages of 100 ms
    options.page_duration_ms = 100;

    mem = ov_format_from_memory(0, 128, OV_WRITE);
    ogg = ov_format_as(mem, "ogg", &options, 0);

    for (size_t i = 0; i < 5; ++i) {
        testrun(4 == ov_format_payload_write_chunk(ogg, &packet));
    }

    written = ov_format_get_memory(mem);
    testrun(27 + 5 + 5 * 4 == written.length);

    ogg = ov_format_close_non_recursive(ogg);
    mem = ov_format_close(mem);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Parts: 0 pages lost, 1 the rest of a packet first, 2 pages refused */
static int check_damaged_stream(int part) {

    testrun(ov_format_ogg_install(0));

    /* Pages: 0 "first" + start of big, 1 continues big, 2 continues and
     * ends big, 3 "after" */

    size_t big_octets = 2 * 255 * 255;
    char *big = calloc(1, big_octets + 1);
    memset(big, 'b', big_octets);

    char const *chunks[] = {"first", big, "after", 0};

    ov_buffer *stream = ogg_stream(9, chunks, " p", 0);
    testrun(0 != stream);

    pages p = split_pages(stream);
    testrun(4 == p.num);

    // the stream of the first page
    ov_format_ogg_options first = {0};

    uint8_t *damaged = calloc(1, stream->length + 100);
    size_t octets = 0;
    ov_format *ogg = 0;

    // all of it
    octets = pages_join(damaged, &p, (int[]){0, 1, 2, 3, -1});

    ogg = read_ogg(damaged, octets, &first);
    testrun(chunk_read_is(ogg, "first"));
    testrun(chunk_read_is(ogg, big));
    testrun(chunk_read_is(ogg, "after"));
    testrun(chunk_read_is(ogg, 0));
    ogg = ov_format_close(ogg);

    /* Page 1 lost: page 2 continues a packet, but not the one of page 0.
     * They are not joined into one packet. */

    octets = pages_join(damaged, &p, (int[]){0, 2, 3, -1});

    if (0 != part)
        goto leading_rest;


    ogg = read_ogg(damaged, octets, &first);
    testrun(chunk_read_is(ogg, "first"));
    testrun(chunk_read_is(ogg, "after"));
    testrun(chunk_read_is(ogg, 0));
    ogg = ov_format_close(ogg);

    /* Pages 1 and 2 lost: page 3 does not continue the packet open on
     * page 0. They are not joined into one packet. */

    octets = pages_join(damaged, &p, (int[]){0, 3, -1});

    ogg = read_ogg(damaged, octets, &first);
    testrun(chunk_read_is(ogg, "first"));
    testrun(chunk_read_is(ogg, "after"));
    testrun(chunk_read_is(ogg, 0));
    ogg = ov_format_close(ogg);

leading_rest:

    /* The first page read continues a packet: its rest is dropped, not
     * taken for a packet */

    if (2 == part)
        goto refused;

    octets = pages_join(damaged, &p, (int[]){2, 3, -1});

    ogg = read_ogg(damaged, octets, &first);
    testrun(chunk_read_is(ogg, "after"));
    testrun(chunk_read_is(ogg, 0));
    ogg = ov_format_close(ogg);

    if (1 == part)
        goto finish;

refused:

    /* A page whose checksum does not fit does not end the stream for
     * good: the next page is found. */

    octets = pages_join(damaged, &p, (int[]){0, 1, 2, 3, -1});
    damaged[p.octets[0] - 1] ^= 0xff;

    ogg = read_ogg(damaged, octets, &first);
    testrun(0 != ogg);
    // page 0 skipped, the rest of big on 1 and 2 dropped
    testrun(chunk_read_is(ogg, "after"));
    testrun(chunk_read_is(ogg, 0));
    ogg = ov_format_close(ogg);

    /* Garbage between pages, with a capture pattern in it */

    octets = pages_join(damaged, &p, (int[]){0, 1, 2, -1});

    char const *garbage = "garbage OggS garbage";
    memcpy(damaged + octets, garbage, strlen(garbage));
    octets += strlen(garbage);
    memcpy(damaged + octets, p.start[3], p.octets[3]);
    octets += p.octets[3];

    ogg = read_ogg(damaged, octets, &first);
    testrun(chunk_read_is(ogg, "first"));
    testrun(chunk_read_is(ogg, big));
    testrun(chunk_read_is(ogg, "after"));
    testrun(chunk_read_is(ogg, 0));
    ogg = ov_format_close(ogg);

    /* A page cut off, the next page within what was read for it */

    octets = pages_join(damaged, &p, (int[]){0, 1, -1});
    // page 2 without its last half
    memcpy(damaged + octets, p.start[2], p.octets[2] / 2);
    octets += p.octets[2] / 2;
    memcpy(damaged + octets, p.start[3], p.octets[3]);
    octets += p.octets[3];

    ogg = read_ogg(damaged, octets, &first);
    testrun(chunk_read_is(ogg, "first"));
    testrun(chunk_read_is(ogg, "after"));
    testrun(chunk_read_is(ogg, 0));
    ogg = ov_format_close(ogg);

    // garbage only
    memset(damaged, 'g', 1000);
    ogg = read_ogg(damaged, 1000, &first);
    testrun(0 != ogg);
    testrun(chunk_read_is(ogg, 0));
    ogg = ov_format_close(ogg);

finish:

    free(damaged);
    free(big);
    stream = ov_buffer_free(stream);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_lost_pages(void) { return check_damaged_stream(0); }
static int check_leading_rest(void) { return check_damaged_stream(1); }
static int check_refused_pages(void) { return check_damaged_stream(2); }

/*----------------------------------------------------------------------------*/

static int check_select_stream_behind_bos(void) {

    testrun(ov_format_ogg_install(0));

    /* Streams grouped: the BOS pages first, the other pages behind them.
     * A stream selected behind its BOS page is read, not searched for its
     * BOS page up to the end of the file. */

    char const *chunks_a[] = {"a0", "a1", "a2", 0};
    char const *chunks_b[] = {"b0", "b1", "b2", 0};

    ov_buffer *a = ogg_stream(0xa, chunks_a, "pp", 0);
    ov_buffer *b = ogg_stream(0xb, chunks_b, "pp", 0);

    pages pa = split_pages(a);
    pages pb = split_pages(b);

    testrun(3 == pa.num);
    testrun(3 == pb.num);

    // the stream of the first page
    ov_format_ogg_options first = {0};

    uint8_t grouped[1024] = {0};
    size_t octets = 0;

    for (size_t i = 0; i < 3; ++i) {

        memcpy(grouped + octets, pa.start[i], pa.octets[i]);
        octets += pa.octets[i];
        memcpy(grouped + octets, pb.start[i], pb.octets[i]);
        octets += pb.octets[i];
    }

    ov_format *ogg = read_ogg(grouped, octets, &first);
    testrun(0 != ogg);

    testrun(chunk_read_is(ogg, "a0"));
    testrun(chunk_read_is(ogg, "a1"));

    // the BOS page of b is behind
    testrun(ov_format_ogg_select_stream(ogg, 0xb));

    testrun(chunk_read_is(ogg, "b1"));
    testrun(chunk_read_is(ogg, "b2"));
    testrun(chunk_read_is(ogg, 0));

    ogg = ov_format_close(ogg);

    // selected by the options, without its BOS page in the file
    octets = 0;

    for (size_t i = 1; i < 3; ++i) {

        memcpy(grouped + octets, pa.start[i], pa.octets[i]);
        octets += pa.octets[i];
        memcpy(grouped + octets, pb.start[i], pb.octets[i]);
        octets += pb.octets[i];
    }

    ov_format_ogg_options select_b = {.stream_serial = 0xb};

    ogg = read_ogg(grouped, octets, &select_b);
    testrun(0 != ogg);
    testrun(chunk_read_is(ogg, "b1"));
    testrun(chunk_read_is(ogg, "b2"));
    testrun(chunk_read_is(ogg, 0));
    ogg = ov_format_close(ogg);

    a = ov_buffer_free(a);
    b = ov_buffer_free(b);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_has_more_data_last_page(void) {

    testrun(ov_format_ogg_install(0));

    /* Three packets on one page: the lower layer is at its end as soon as
     * the page was read, the packets are still there. */

    char const *chunks[] = {"one", "two", "three", 0};

    ov_buffer *stream = ogg_stream(7, chunks, "", 0);
    testrun(0 != stream);

    ov_format *ogg = read_ogg(stream->start, stream->length, 0);
    testrun(0 != ogg);

    size_t read = 0;
    char const *expected[] = {"one", "two", "three"};

    while (ov_format_has_more_data(ogg)) {

        // the pages without content at the end: nothing, and the end
        if (3 <= read) {
            testrun(chunk_read_is(ogg, 0));
            continue;
        }

        testrun(chunk_read_is(ogg, expected[read]));
        ++read;
    }

    testrun(3 == read);
    testrun(!ov_format_has_more_data(ogg));
    testrun(chunk_read_is(ogg, 0));
    testrun(!ov_format_has_more_data(ogg));

    ogg = ov_format_close(ogg);

    stream = ov_buffer_free(stream);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_get_memory_is_complete(void) {

    testrun(ov_format_ogg_install(0));

    /* The memory of an OGG format which is still open: all packets
     * written, and the end of the stream. The last page was written with
     * the close only. */

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 3,
    };

    ov_format *mem = ov_format_from_memory(0, 128, OV_WRITE);
    ov_format *ogg = ov_format_as(mem, "ogg", &options, 0);
    testrun(0 != ogg);

    // nothing written: nothing in the memory
    testrun(0 == ov_format_get_memory(ogg).length);

    testrun(0 < write_chunk_to(ogg, "first"));
    testrun(0 < write_chunk_to(ogg, "second"));

    ov_buffer written = ov_format_get_memory(ogg);
    testrun(27 < written.length);

    ov_buffer *copy = ov_buffer_create(written.length);
    testrun(0 != copy);
    memcpy(copy->start, written.start, written.length);
    copy->length = written.length;

    pages p = split_pages(copy);
    testrun(1 <= p.num);
    // the last page ends the stream
    testrun(0 != (0x04 & p.start[p.num - 1][5]));

    ov_format *in = read_ogg(copy->start, copy->length, 0);
    testrun(0 != in);
    testrun(chunk_read_is(in, "first"));
    testrun(chunk_read_is(in, "second"));
    testrun(chunk_read_is(in, 0));
    in = ov_format_close(in);

    // asked again, and closed: the stream is ended once
    testrun(copy->length == ov_format_get_memory(ogg).length);

    ogg = ov_format_close_non_recursive(ogg);
    testrun(copy->length == ov_format_get_memory(mem).length);

    mem = ov_format_close(mem);
    copy = ov_buffer_free(copy);

    /* A last page which cannot be written: no memory, instead of a
     * stream without end. The memory is fixed here, and too small. */

    uint8_t small[40] = {0};

    mem = ov_format_from_memory(small, sizeof(small), OV_WRITE);
    ogg = ov_format_as(mem, "ogg", &options, 0);
    testrun(0 != ogg);
    testrun(0 < write_chunk_to(ogg, "a packet which does not fit in there"));
    testrun(0 == ov_format_get_memory(ogg).length);
    ogg = ov_format_close(ogg);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_get_memory_ends_stream(void) {

    testrun(ov_format_ogg_install(0));

    /* ov_format_get_memory() of an OGG format ends its stream. What is
     * written afterwards is refused, it must not start a second stream
     * with the same serial behind the end of the first one. */

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 3,
    };

    ov_format *mem = ov_format_from_memory(0, 128, OV_WRITE);
    ov_format *ogg = ov_format_as(mem, "ogg", &options, 0);
    testrun(0 != ogg);

    // nothing written, nothing ended: writing is possible
    testrun(0 == ov_format_get_memory(ogg).length);
    testrun(0 < write_chunk_to(ogg, "first"));

    size_t ended = ov_format_get_memory(ogg).length;
    testrun(27 < ended);

    testrun(-1 == write_chunk_to(ogg, "second"));
    testrun(-1 == ov_format_ogg_write_packet(
                      ogg, &(ov_buffer){.start = (uint8_t *)"abc", .length = 3},
                      960));
    testrun(!ov_format_ogg_new_page(ogg, -1));

    // nothing was added, and there is one stream only
    ov_buffer written = ov_format_get_memory(ogg);
    testrun(ended == written.length);

    pages p = split_pages(&written);
    testrun(1 == p.num);
    testrun(0x06 == (0x06 & p.start[0][5]));

    // a new stream is asked for: written to again
    testrun(ov_format_ogg_new_stream(ogg, 4));
    testrun(0 < write_chunk_to(ogg, "third"));

    written = ov_format_get_memory(ogg);
    testrun(ended < written.length);

    p = split_pages(&written);
    testrun(2 == p.num);
    testrun(3 == decode_32(p.start[0] + 14));
    testrun(4 == decode_32(p.start[1] + 14));
    testrun(0x06 == (0x06 & p.start[1][5]));

    ogg = ov_format_close(ogg);

    /* A last page which could not be written: the failure stays, a second
     * call does not return what is there of the stream as a success. */

    uint8_t small[40] = {0};

    mem = ov_format_from_memory(small, sizeof(small), OV_WRITE);
    ogg = ov_format_as(mem, "ogg", &options, 0);
    testrun(0 != ogg);
    testrun(0 < write_chunk_to(ogg, "a packet which does not fit in there"));
    testrun(0 == ov_format_get_memory(ogg).start);
    testrun(0 == ov_format_get_memory(ogg).start);
    testrun(-1 == write_chunk_to(ogg, "x"));
    testrun(0 == ov_format_get_memory(ogg).start);
    ogg = ov_format_close(ogg);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_close_checked(void) {

    testrun(ov_format_ogg_install(0));

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 3,
    };

    /* The last page is 27 octets header, 1 octet segment table and the 5
     * octets of the packet. Memory of 1 octet less, of exactly that and of
     * 1 octet more: ov_format_close() tells if it does not fit. */

    uint8_t small[34] = {0};

    for (size_t size = 32; size <= 34; ++size) {

        ov_format *mem = ov_format_from_memory(small, size, OV_WRITE);
        ov_format *ogg = ov_format_as(mem, "ogg", &options, 0);
        testrun(0 != ogg);
        testrun(0 < write_chunk_to(ogg, "12345"));

        bool ok = (32 == size);
        testrun(0 == ov_format_close_checked(ogg, &ok));
        testrun(ok == (32 < size));
    }

    /* Failed when the memory was asked for already: the close reports it
     * as well, the stream has no end. */

    ov_format *mem = ov_format_from_memory(small, 32, OV_WRITE);
    ov_format *ogg = ov_format_as(mem, "ogg", &options, 0);
    testrun(0 != ogg);
    testrun(0 < write_chunk_to(ogg, "12345"));
    testrun(0 == ov_format_get_memory(ogg).start);

    bool ok = true;
    testrun(0 == ov_format_close_checked(ogg, &ok));
    testrun(!ok);

    // nothing written: nothing to end
    mem = ov_format_from_memory(small, 32, OV_WRITE);
    ogg = ov_format_as(mem, "ogg", &options, 0);
    testrun(0 != ogg);

    ok = false;
    testrun(0 == ov_format_close_checked(ogg, &ok));
    testrun(ok);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_new_stream_failure_stays(void) {

    testrun(ov_format_ogg_install(0));

    /* The end of a stream cannot be written when the next one is asked
     * for: ov_format_ogg_new_stream() failed, but the next write started a
     * stream behind what was written of the page. */

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 3,
    };

    uint8_t small[32] = {0};

    ov_format *mem = ov_format_from_memory(small, sizeof(small), OV_WRITE);
    ov_format *ogg = ov_format_as(mem, "ogg", &options, 0);
    testrun(0 != ogg);
    testrun(0 < write_chunk_to(ogg, "12345"));

    testrun(!ov_format_ogg_new_stream(ogg, 4));

    testrun(-1 == write_chunk_to(ogg, "x"));
    testrun(!ov_format_ogg_new_page(ogg, -1));
    testrun(!ov_format_ogg_new_stream(ogg, 5));
    testrun(0 == ov_format_get_memory(ogg).start);

    bool ok = true;
    testrun(0 == ov_format_close_checked(ogg, &ok));
    testrun(!ok);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A lower format whose n-th write fails once; all others go to the memory
 * below. */

static int flaky_writes = 0;
static int flaky_fail_at = 0;

static ssize_t flaky_write_chunk(ov_format *f, ov_buffer const *chunk,
                                 void *data) {

    UNUSED(data);

    if (++flaky_writes == flaky_fail_at) {
        return -1;
    }

    return ov_format_payload_write_chunk(f, chunk);
}

static int check_page_failure_stays(void) {

    testrun(ov_format_ogg_install(0));

    /* Each packet of 20 ms fills a page of 20 ms: a page is two writes
     * into the lower format (header, content). A page in the middle of the
     * stream cannot be written: the next packets must not go behind (half
     * of) it, and the close must not say the stream is complete. */

    ov_format_ogg_options options = {
        .chunk_length_ms = 20,
        .samplerate_hz = 48000,
        .stream_serial = 3,
        .page_duration_ms = 20,
    };

    ov_format_handler flaky = {.write_chunk = flaky_write_chunk};

    // fails in the header (3) and in the content (4) of the second page
    for (int fail_at = 3; fail_at <= 4; ++fail_at) {

        flaky_writes = 0;
        flaky_fail_at = fail_at;

        ov_format *mem = ov_format_from_memory(0, 64, OV_WRITE);
        testrun(0 != mem);
        ov_format *lower = ov_format_wrap(mem, "flaky", &flaky, 0);
        testrun(0 != lower);
        ov_format *ogg = ov_format_as(lower, "ogg", &options, 0);
        testrun(0 != ogg);

        testrun(0 < write_chunk_to(ogg, "12345"));
        testrun(2 == flaky_writes);
        testrun(-1 == write_chunk_to(ogg, "12345"));

        int writes = flaky_writes;

        testrun(-1 == write_chunk_to(ogg, "12345"));
        testrun(!ov_format_ogg_new_page(ogg, -1));
        testrun(!ov_format_ogg_new_stream(ogg, 4));
        testrun(0 == ov_format_get_memory(ogg).start);

        bool ok = true;
        testrun(0 == ov_format_close_checked(ogg, &ok));
        testrun(!ok);

        // nothing goes behind the page which failed
        testrun(writes == flaky_writes);
    }

    // ov_format_ogg_new_page() which cannot write its page
    flaky_writes = 0;
    flaky_fail_at = 1;

    ov_format *mem = ov_format_from_memory(0, 64, OV_WRITE);
    ov_format *lower = ov_format_wrap(mem, "flaky", &flaky, 0);
    options.page_duration_ms = 0;
    ov_format *ogg = ov_format_as(lower, "ogg", &options, 0);
    testrun(0 != ogg);

    testrun(0 < write_chunk_to(ogg, "12345"));
    testrun(!ov_format_ogg_new_page(ogg, -1));
    testrun(-1 == write_chunk_to(ogg, "12345"));

    bool ok = true;
    testrun(0 == ov_format_close_checked(ogg, &ok));
    testrun(!ok);

    ov_format_registry_clear(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_format_ogg", test_ov_format_ogg_install, check_close_checked, check_new_stream_failure_stays,
            check_page_failure_stays,
            check_has_more_data_last_page, check_get_memory_is_complete,
            check_get_memory_ends_stream,
            check_chunk_boundaries_and_streams,
            check_first_stream_without_options, check_granule_positions,
            check_page_duration, check_lost_pages, check_leading_rest,
            check_refused_pages,
            check_select_stream_behind_bos, test_impl_write_chunk,
            test_crc_ogg, test_impl_next_chunk, test_ov_format_ogg_new_stream,
            test_ov_format_ogg_select_stream, tear_down);

/*----------------------------------------------------------------------------*/
