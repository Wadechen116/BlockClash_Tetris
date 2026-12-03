#include <QtTest>
#include "blockclash/Protocol.h"
#include <functional>
using namespace blockclash::proto;

class TstProtocol : public QObject {
    Q_OBJECT
private slots:
    void parseRejectsMalformed() {
        QVERIFY(!parse("not json"));
        QVERIFY(!parse("[1,2]"));
        QVERIFY(!parse("{\"x\":1}"));
        QVERIFY(!parse("{\"t\":5}"));
        QVERIFY(!parse("{\"t\":\"\"}"));
        QVERIFY(parse("{\"t\":\"hello\"}"));
    }
    void helloRoundTrip() {
        auto m = parse(toBytes(hello("amy", "tok")));
        QVERIFY(m); QCOMPARE(typeOf(*m), QString("hello"));
        QCOMPARE(m->value("token").toString(), QString("tok"));
        QVERIFY(!hello("amy").contains("token"));
        QCOMPARE(withRid(shopList(), "r1").value("rid").toString(), QString("r1"));
    }
    void queueClamp() {
        QCOMPARE(queue("casual", 9).value("teamSize").toInt(), 5);
        QCOMPARE(queue("casual", 0).value("teamSize").toInt(), 1);
    }
    void boardCodec() {
        QByteArray b(kBoardBytes, 0); b[0] = 8; b[199] = 7;
        auto d = decodeBoard(encodeBoard(b)); QVERIFY(d); QCOMPARE(*d, b);
        QVERIFY(!decodeBoard(encodeBoard(QByteArray(199, 0))));
        QByteArray bad(kBoardBytes, 0); bad[5] = 9; QVERIFY(!decodeBoard(encodeBoard(bad)));
        QVERIFY(!decodeBoard("@@@notbase64"));
    }
    void welcomeAndProfile() {
        Profile p; p.id = "p1"; p.name = "n"; p.coins = 120; p.mmr = 1500; p.inventory = {{"theme.neon", 1}}; p.theme = "theme.neon";
        QString tok;
        auto w = parseWelcome(welcome("p1", "T", p), &tok);
        QVERIFY(w); QCOMPARE(tok, QString("T")); QCOMPARE(w->second.coins, 120);
        QCOMPARE(w->second.inventory.size(), 1); QCOMPARE(w->second.theme, QString("theme.neon"));
        QJsonObject broken = welcome("p1", "T", p); broken.remove("profile");
        QVERIFY(!parseWelcome(broken, nullptr));
        QVERIFY(!parseWelcome(shopList(), nullptr));
    }
    void catalogAndPurchase() {
        auto c = parseShopCatalog(shopCatalog({{"s1", "皮膚", "skin", "coins", 50, false}}));
        QVERIFY(c); QCOMPARE(c->size(), 1); QCOMPARE(c->at(0).price, 50); QCOMPARE(c->at(0).name, QString("皮膚"));
        QJsonObject junk{{"t", "shop_catalog"}, {"items", QJsonArray{1, "x", QJsonObject{{"sku", "a"}}}}};
        QVERIFY(!parseShopCatalog(junk));   // strict: one bad item rejects the message
        Profile p; p.id = "x";
        auto po = parsePurchaseOk(purchaseOk("pid", p)); QVERIFY(po); QCOMPARE(po->first, QString("pid"));
    }
    void matchFoundRoundTrip() {
        MatchFound m; m.matchId = "m"; m.seed = 0xFFFFFFFFFFFFFFF1ULL; m.teamSize = 1; m.youId = "a"; m.youTeam = 1; m.youSlot = 0;
        m.players = {{"a", "A", 1, 0}, {"b", "B", 0, 0}};
        auto r = parseMatchFound(matchFound(m));
        QVERIFY(r); QCOMPARE(r->seed, m.seed); QCOMPARE(r->players.size(), 2); QCOMPARE(r->youTeam, 1);
        m.seed = 12345; r = parseMatchFound(matchFound(m)); QVERIFY(r); QCOMPARE(r->seed, quint64(12345));
        auto bad = matchFound(m); bad.insert("teamSize", 7); QVERIFY(!parseMatchFound(bad));
        bad = matchFound(m); bad.insert("seed", "abc"); QVERIFY(!parseMatchFound(bad));
        // 2v2 needs exactly 4 players
        MatchFound t = m; t.teamSize = 2; QVERIFY(!parseMatchFound(matchFound(t)));
        t.players = {{"a", "A", 1, 0}, {"b", "B", 0, 0}, {"c", "C", 0, 1}, {"d", "D", 1, 1}}; QVERIFY(parseMatchFound(matchFound(t)));
        t.players[3].playerId = "a"; QVERIFY(!parseMatchFound(matchFound(t)));   // duplicate id
        MatchFound u = m; u.youId = "zz"; QVERIFY(!parseMatchFound(matchFound(u)));   // you not in players
    }
    // PROTOCOL.md 1c618c65: match_found.rulesDocVersion + items[].sku, slot = index into shop_catalog.rules.items
    void loadoutSkuAndRulesDoc() {
        MatchFound m; m.matchId = "m"; m.seed = 1; m.teamSize = 1; m.youId = "a";
        m.players = {{"a", "A", 0, 0}, {"b", "B", 1, 0}};
        auto j = matchFound(m);
        j.insert("rulesVersion", 1); j.insert("rulesDocVersion", "bc-rules-1");
        j.insert("items", QJsonArray{QJsonObject{{"slot", 0}, {"itemId", 1}, {"uses", 3}, {"cooldown", 600}, {"sku", "item_haste"}},
                                     QJsonObject{{"slot", 2}, {"itemId", 3}, {"uses", 1}, {"cooldown", 0}, {"sku", "item_obscure"}}});
        auto r = parseMatchFound(j);
        QVERIFY(r); QCOMPARE(r->rulesDocVersion, QString("bc-rules-1"));
        QCOMPARE(r->items.size(), 2); QCOMPARE(r->items[0].sku, QString("item_haste")); QCOMPARE(r->items[1].sku, QString("item_obscure"));
        // slots resolve by sku against the catalog rules document
        QJsonObject cat = shopCatalog({}); cat.insert("rules", QJsonObject{{"rulesVersion", "bc-rules-1"}, {"contentHash", "e5093a63"},
            {"items", QJsonArray{QJsonObject{{"sku", "item_haste"}, {"itemId", 1}, {"kind", "gravity_up"}, {"cooldownFrames", 600}, {"durationFrames", 300}, {"target", "opponent"}},
                                 QJsonObject{{"sku", "item_slow"}, {"itemId", 2}, {"kind", "gravity_down"}, {"cooldownFrames", 600}, {"durationFrames", 300}, {"target", "opponent"}},
                                 QJsonObject{{"sku", "item_obscure"}, {"itemId", 3}, {"kind", "preview_hide"}, {"cooldownFrames", 900}, {"durationFrames", 300}, {"target", "opponent"}}}}});
        const auto cr = parseCatalogRules(cat);
        QVERIFY(cr); QCOMPARE(cr->rulesVersion, r->rulesDocVersion);
        for (const auto& li : r->items) {
            QVERIFY(li.slot < cr->items.size());
            QCOMPARE(cr->items[li.slot].sku, li.sku); QCOMPARE(cr->items[li.slot].itemId, li.itemId);
        }
        // older servers: both fields optional
        auto old = j; old.remove("rulesDocVersion"); auto oi = old.value("items").toArray(); auto o0 = oi[0].toObject(); o0.remove("sku"); oi[0] = o0; old.insert("items", oi);
        auto ro = parseMatchFound(old); QVERIFY(ro); QVERIFY(ro->rulesDocVersion.isEmpty()); QVERIFY(ro->items[0].sku.isEmpty());
        // strictly typed when present
        auto bad = j; bad.insert("rulesDocVersion", 1); QVERIFY(!parseMatchFound(bad));
        bad = j; bad.insert("rulesDocVersion", ""); QVERIFY(!parseMatchFound(bad));
        bad = j; auto bi = bad.value("items").toArray(); auto b0 = bi[0].toObject(); b0.insert("sku", 7); bi[0] = b0; bad.insert("items", bi); QVERIFY(!parseMatchFound(bad));
    }
    void serverAdditiveFields() {
        MatchFound m; m.matchId = "m"; m.seed = 77; m.teamSize = 1; m.youId = "a";
        m.players = {{"a", "A", 0, 0}, {"b", "B", 1, 0}};
        auto j = matchFound(m);
        QCOMPARE(j.value("seed").toString(), QString("77"));   // u64 always a decimal string
        j.insert("mode", "casual"); j.insert("tickRate", 60); j.insert("frame", 120); j.insert("rulesVersion", 3); j.insert("resume", true);
        j.insert("items", QJsonArray{QJsonObject{{"slot", 0}, {"itemId", 5}, {"uses", 2}, {"cooldown", 300}}});
        auto r = parseMatchFound(j);
        QVERIFY(r); QVERIFY(r->resume); QCOMPARE(r->frame, qint64(120)); QCOMPARE(r->rulesVersion, 3); QCOMPARE(r->mode, QString("casual"));
        QCOMPARE(r->items.size(), 1); QCOMPARE(r->items[0].itemId, 5); QCOMPARE(r->items[0].cooldown, 300);
        auto bad = j; bad.insert("resume", "yes"); QVERIFY(!parseMatchFound(bad));
        bad = j; bad.insert("items", QJsonArray{QJsonObject{{"slot", 0}}}); QVERIFY(!parseMatchFound(bad));

        Snap s; s.matchId = "m"; s.frame = 9;
        SnapPlayer p; p.playerId = "a"; p.board = QByteArray(kBoardBytes, 0); s.players = {p};
        auto sj = snap(s);
        auto pl = sj.value("players").toArray(); auto po = pl[0].toObject();
        po.insert("px", 4); po.insert("py", 19); po.insert("pr", 2); po.insert("connected", false); po.insert("shield", 3);
        po.insert("previewHidden", true); po.insert("holdLocked", true); po.insert("boardShake", true);
        pl[0] = po; sj.insert("players", pl);
        auto sr = parseSnap(sj);
        QVERIFY(sr); const auto& q = sr->players[0];
        QVERIFY(q.hasPiecePos); QCOMPARE(q.px, 4); QCOMPARE(q.pr, 2); QVERIFY(!q.connected); QCOMPARE(q.shield, 3);
        QVERIFY(q.previewHidden && q.holdLocked && q.boardShake);
        po.insert("pr", 9); pl[0] = po; sj.insert("players", pl); QVERIFY(!parseSnap(sj));
        po.insert("pr", 1); po.remove("py"); pl[0] = po; sj.insert("players", pl); QVERIFY(!parseSnap(sj));   // partial piece pos

        QCOMPARE(typeOf(ping()), QString("ping"));
        QVERIFY(itemRejectReasons().contains("stale_frame"));
        QJsonObject peer{{"t", "p2p_peer"}, {"addr", "1.2.3.4"}, {"port", 7000}, {"seed", "18446744073709551615"}, {"host", true},
                         {"peerId", "p9"}, {"peerName", "Bob"}};
        auto pp = parseP2pPeer(peer); QVERIFY(pp); QCOMPARE(pp->peerName, QString("Bob")); QCOMPARE(pp->seed, quint64(18446744073709551615ULL));
    }
    void p2pRegistrationFields() {
        // sessionPubKey: canonical unpadded base64url of exactly 32 bytes
        const QString k = QString::fromLatin1(QByteArray(32, '\x7f').toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
        QVERIFY(isSessionPubKey(k));
        QVERIFY(!isSessionPubKey(k + "="));                       // padding
        QVERIFY(!isSessionPubKey(k.left(42)));                    // short
        QVERIFY(!isSessionPubKey(QString(k).replace(0, 1, "+"))); // standard alphabet
        QString nc = k; nc[42] = QLatin1Char(nc[42] == QLatin1Char('8') ? '9' : '8');
        QVERIFY(!isSessionPubKey(nc));                            // non-canonical trailing bits
        QVERIFY(!isSessionPubKey(QString()));
        QCOMPARE(p2pOffer({}, k).value("sessionPubKey").toString(), k);
        QVERIFY(!p2pOffer().contains("sessionPubKey"));
        QCOMPARE(p2pJoin("ABCDEF", k).value("sessionPubKey").toString(), k);
        // p2p_peer registration fields: all-or-none, strict formats
        P2pPeer p{"1.2.3.4", 7000, 42, true, "p9", "Bob", "p2p-0123456789", "ABCDEFGH2345JKLM", 1800000000};
        auto pp = parseP2pPeer(p2pPeer(p)); QVERIFY(pp);
        QCOMPARE(pp->matchId, p.matchId); QCOMPARE(pp->p2pCode, p.p2pCode); QCOMPARE(pp->expiresAt, p.expiresAt);
        auto legacy = parseP2pPeer(p2pPeer({"1.2.3.4", 7000, 42, true})); QVERIFY(legacy); QVERIFY(legacy->matchId.isEmpty());
        auto bad = [&](const char* key, const QJsonValue& v) { auto o = p2pPeer(p); if (v.isUndefined()) o.remove(key); else o[key] = v; return !parseP2pPeer(o); };
        QVERIFY(bad("matchId", QJsonValue::Undefined)); QVERIFY(bad("p2pCode", QJsonValue::Undefined)); QVERIFY(bad("expiresAt", QJsonValue::Undefined));
        QVERIFY(bad("matchId", "short")); QVERIFY(bad("matchId", "p2p match id")); QVERIFY(bad("matchId", QString(129, 'a')));
        QVERIFY(bad("p2pCode", "abcdef")); QVERIFY(bad("p2pCode", "ABC")); QVERIFY(bad("p2pCode", QString(17, 'A')));
        QVERIFY(bad("expiresAt", 0)); QVERIFY(bad("expiresAt", "1800000000")); QVERIFY(bad("expiresAt", 1.5));
    }
    void snapRoundTrip() {
        Snap s; s.matchId = "m"; s.frame = 33;
        SnapPlayer p; p.playerId = "a"; p.board = QByteArray(kBoardBytes, 1); p.piece = 3; p.next = {1, 2, 3}; p.score = 900; p.alive = false;
        s.players = {p};
        auto r = parseSnap(snap(s)); QVERIFY(r); QCOMPARE(r->frame, 33);
        QCOMPARE(r->players[0].board, p.board); QCOMPARE(r->players[0].next.size(), 3); QVERIFY(!r->players[0].alive);
        auto bad = snap(s); QJsonArray pl = bad["players"].toArray(); QJsonObject o = pl[0].toObject(); o["board"] = "AAAA"; pl[0] = o; bad["players"] = pl;
        QVERIFY(!parseSnap(bad));
    }
    void misc() {
        auto g = parseGarbage(garbage("m", "a", "b", 4, 120, 0xFFFFFFFFu)); QVERIFY(g); QCOMPARE(g->lines, 4); QCOMPARE(g->holeSeed, 0xFFFFFFFFu); QCOMPARE(g->frame, 120);
        QVERIFY(!parseGarbage(garbage("m", "a", "b", -1, 1, 1)));
        // I-31 readyFrame: optional (absent -> frame), must be frame or frame+1
        QCOMPARE(parseGarbage(garbage("m", "a", "b", 4, 120, 1))->readyFrame, qint64(-1));
        QCOMPARE(parseGarbage(garbage("m", "a", "b", 4, 120, 1))->effectiveReadyFrame(), qint64(120));
        QCOMPARE(parseGarbage(garbage("m", "a", "b", 4, 120, 1, 121))->effectiveReadyFrame(), qint64(121));
        QCOMPARE(parseGarbage(garbage("m", "a", "b", 4, 120, 1, 120))->readyFrame, qint64(120));
        QVERIFY(!parseGarbage(garbage("m", "a", "b", 4, 120, 1, 122)));
        QVERIFY(!parseGarbage(garbage("m", "a", "b", 4, 120, 1, 119)));
        { QJsonObject bad = garbage("m", "a", "b", 4, 120, 1); bad.insert("readyFrame", "121"); QVERIFY(!parseGarbage(bad)); }
        MatchEnd e; e.matchId = "m"; e.winnerTeam = 1; e.settlement = "awaiting"; e.results = {{"a", 1, true}};
        auto er = parseMatchEnd(matchEnd(e)); QVERIFY(er); QCOMPARE(er->settlement, QString("awaiting")); QVERIFY(er->results[0].forfeited);
        auto badEnd = matchEnd(e); badEnd.insert("settlement", "paid"); QVERIFY(!parseMatchEnd(badEnd));
        MatchSettled ms; ms.matchId = "m"; ms.results = {{"a", 25, 0}};
        auto sr = parseMatchSettled(matchSettled(ms)); QVERIFY(sr); QCOMPARE(sr->results[0].coins, qint64(25));
        MatchSettled rj; rj.matchId = "m"; rj.rejected = true; QVERIFY(parseMatchSettled(matchSettled(rj))->rejected);
        auto q = parseQueued(queued(3, 2)); QVERIFY(q); QCOMPARE(q->first, 3);
        auto pa = parseParty(party({"ABC", {{"p1", "玩家", true}, {"p2", "y", false}}})); QVERIFY(pa); QCOMPARE(pa->members.size(), 2);
        QCOMPARE(*parseP2pRoom(p2pRoom("C1")), QString("C1"));
        auto pe = parseP2pPeer(p2pPeer({"1.2.3.4", 7651, 99, true})); QVERIFY(pe); QCOMPARE(pe->port, quint16(7651)); QVERIFY(pe->host);
        auto bp = p2pPeer({"1.2.3.4", 1, 99, true}); bp["port"] = 70000; QVERIFY(!parseP2pPeer(bp));
        auto er2 = parseError(error("E", "msg", "r9")); QVERIFY(er2); QCOMPARE(er2->rid, QString("r9"));
        auto in = parseInput(input("m", 77, 0x81)); QVERIFY(in); QCOMPARE(in->keys, quint16(0x81));
        QJsonObject fr{{"t", "input"}, {"matchId", "m"}, {"frame", 1.5}, {"keys", 1}}; QVERIFY(!parseInput(fr));
    }
    void p2pMessages() {
        auto h = parseP2pHello(p2pHello("bob")); QVERIFY(h); QCOMPARE(h->version, kVersion); QVERIFY(!h->seed);
        auto hh = parseP2pHello(p2pHelloHost("h", 0xFFFFFFFFFFFFFFFFULL, 8, 1));
        QVERIFY(hh); QCOMPARE(*hh->seed, 0xFFFFFFFFFFFFFFFFULL); QCOMPARE(*hh->das, 8); QCOMPARE(*hh->arr, 1);
        auto hj = p2pHelloJoin("j", 99, 1); QVERIFY(!parseP2pHello(hj));   // das out of range
        auto r = parseResumed(resumed("m", 5)); QVERIFY(r); QCOMPARE(r->frame, 5);
        QCOMPARE(typeOf(resume("m", 3)), QString("resume"));
        auto i = parseP2pInput(p2pInput(10, 0xFFFF)); QVERIFY(i); QCOMPARE(i->second, quint16(0xFFFF));
        auto x = parseP2pHash(p2pHash(60, 0xDEADBEEFu)); QVERIFY(x); QCOMPARE(x->second, 0xDEADBEEFu);
        QJsonObject bad{{"t", "p2p_input"}, {"frame", -1}, {"keys", 1}}; QVERIFY(!parseP2pInput(bad));
    }
    // I-22: P2P extension fields documented in docs/PROTOCOL.md ("P2P 直連擴充欄位"): hello seed (u64 string) /
    // das / arr ranges, p2p_input item {slot 0..7, target self|enemy|ally}.
    void p2pExtensionFields() {
        const QJsonObject hh = p2pHelloHost("h", 18446744073709551615ULL, 0, 60);
        QVERIFY(hh.value("seed").isString()); QCOMPARE(hh.value("seed").toString(), QString("18446744073709551615"));
        QVERIFY(parseP2pHello(hh));
        QJsonObject x = hh; x["seed"] = 5; QCOMPARE(*parseP2pHello(x)->seed, quint64(5));   // a non-negative JSON integer is also accepted
        x = hh; x["seed"] = -5; QVERIFY(!parseP2pHello(x));
        x = hh; x["seed"] = "18446744073709551616"; QVERIFY(!parseP2pHello(x));               // > u64 max
        x = hh; x["seed"] = "abc"; QVERIFY(!parseP2pHello(x));
        x = hh; x["arr"] = 61; QVERIFY(!parseP2pHello(x));
        x = hh; x["das"] = -1; QVERIFY(!parseP2pHello(x));
        x = hh; x.remove("das"); x.remove("arr"); x.remove("seed");
        auto opt = parseP2pHello(x); QVERIFY(opt); QVERIFY(!opt->das); QVERIFY(!opt->arr); QVERIFY(!opt->seed);   // all optional
        for (const char* tgt : {"self", "enemy", "ally"}) {
            const QJsonObject in = p2pInput(7, 8, P2pItem{7, QString::fromLatin1(tgt)});
            auto p = parseP2pInputEx(in); QVERIFY(p); QVERIFY(p->item); QCOMPARE(p->item->slot, 7); QCOMPARE(p->item->target, QString::fromLatin1(tgt));
        }
        QVERIFY(!parseP2pInputEx(p2pInput(7, 8)).value().item);   // no item key -> no use
        QJsonObject bi = p2pInput(7, 8, P2pItem{8, "self"}); QVERIFY(!parseP2pInputEx(bi));                 // slot > 7
        bi = p2pInput(7, 8, P2pItem{0, "foe"}); QVERIFY(!parseP2pInputEx(bi));                              // unknown target
        bi = p2pInput(7, 8); bi["item"] = 3; QVERIFY(!parseP2pInputEx(bi));                                 // not an object
    }
    // Every documented field is required and type/range checked: remove or corrupt each in turn.
    void strictRejectsEachFieldCorruption_data() {
        QTest::addColumn<QJsonObject>("good");
        Profile p; p.id = "p"; p.name = "n";
        Snap sn; sn.matchId = "m"; SnapPlayer sp; sp.playerId = "a"; sp.board = QByteArray(kBoardBytes, 0); sp.next = {1, 2}; sn.players = {sp};
        MatchFound mf; mf.matchId = "m"; mf.seed = 1; mf.youId = "a"; mf.players = {{"a", "A", 0, 0}, {"b", "B", 1, 0}};
        MatchEnd me; me.matchId = "m"; me.winnerTeam = 0; me.results = {{"a", 0, false}};
        MatchSettled mst; mst.matchId = "m"; mst.results = {{"a", 1, 2}};
        QTest::newRow("welcome") << welcome("p", "tok", p);
        QTest::newRow("purchase_ok") << purchaseOk("x", p);
        QTest::newRow("catalog") << shopCatalog({{"s", "n", "skin", "coins", 5, false}});
        QTest::newRow("queued") << queued(1, 0);
        QTest::newRow("party") << party({"C", {{"p1", "a", true}}});
        QTest::newRow("match_found") << matchFound(mf);
        QTest::newRow("snap") << snap(sn);
        QTest::newRow("garbage") << garbage("m", "a", "b", 2, 3, 4);
        QTest::newRow("effect") << effect({"m", "freeze", "a", "b", 10, 60});
        QTest::newRow("item_use") << itemUse("m", 5, 1, "b");
        QTest::newRow("match_end") << matchEnd(me);
        QTest::newRow("match_settled") << matchSettled(mst);
        QTest::newRow("p2p_peer") << p2pPeer({"1.1.1.1", 5, 1, false});
        QTest::newRow("p2p_input") << p2pInput(4, 1);
        QTest::newRow("p2p_hash") << p2pHash(60, 1);
        QTest::newRow("input") << input("m", 1, 1);
        QTest::newRow("error") << error("E", "m");
    }
    void strictRejectsEachFieldCorruption() {
        QFETCH(QJsonObject, good);
        auto ok = [](const QJsonObject& m) -> bool {
            const QString t = typeOf(m);
            if (t == "welcome") return bool(parseWelcome(m, nullptr));
            if (t == "purchase_ok") return bool(parsePurchaseOk(m));
            if (t == "shop_catalog") return bool(parseShopCatalog(m));
            if (t == "queued") return bool(parseQueued(m));
            if (t == "party") return bool(parseParty(m));
            if (t == "match_found") return bool(parseMatchFound(m));
            if (t == "snap") return bool(parseSnap(m));
            if (t == "garbage") return bool(parseGarbage(m));
            if (t == "match_end") return bool(parseMatchEnd(m));
            if (t == "match_settled") return bool(parseMatchSettled(m));
            if (t == "p2p_peer") return bool(parseP2pPeer(m));
            if (t == "p2p_input") return bool(parseP2pInput(m));
            if (t == "p2p_hash") return bool(parseP2pHash(m));
            if (t == "input") return bool(parseInput(m));
            if (t == "error") return bool(parseError(m));
            if (t == "effect") return bool(parseEffect(m));
            if (t == "item_use") return bool(parseItemUse(m));
            return false;
        };
        QVERIFY(ok(good));
        // recursively visit every object field; for each: delete it, set wrong type, set absurd value
        std::function<void(QJsonObject&, const std::function<void()>&, QStringList)> visit;
        int checked = 0;
        const QStringList optional = {"msg", "rid", "theme", "skin", "target"};   // documented as optional
        std::function<bool(const QJsonObject&)> root = [&](const QJsonObject&) { return true; };
        // Work on paths: collect leaf paths first
        struct Path { QStringList keys; };
        QList<QList<QVariant>> paths;
        std::function<void(const QJsonValue&, QList<QVariant>)> collect = [&](const QJsonValue& v, QList<QVariant> path) {
            if (v.isObject()) { const auto o = v.toObject(); for (auto it = o.begin(); it != o.end(); ++it) { auto p2 = path; p2 << it.key(); paths << p2; collect(it.value(), p2); } }
            else if (v.isArray()) { const auto a = v.toArray(); for (int i = 0; i < a.size(); ++i) { auto p2 = path; p2 << i; collect(a[i], p2); } }
        };
        collect(good, {});
        std::function<QJsonValue(const QJsonValue&, const QList<QVariant>&, int, const std::optional<QJsonValue>&)> mutate =
            [&](const QJsonValue& v, const QList<QVariant>& path, int i, const std::optional<QJsonValue>& repl) -> QJsonValue {
            if (v.isObject()) {
                QJsonObject o = v.toObject(); const QString k = path[i].toString();
                if (i == path.size() - 1) { if (repl) o[k] = *repl; else o.remove(k); }
                else o[k] = mutate(o[k], path, i + 1, repl);
                return o;
            }
            QJsonArray a = v.toArray(); const int idx = path[i].toInt();
            if (i == path.size() - 1) { if (repl) a[idx] = *repl; else a.removeAt(idx); }
            else a[idx] = mutate(a[idx], path, i + 1, repl);
            return a;
        };
        for (const auto& path : paths) {
            const QString last = path.last().toString();
            if (path.size() == 1 && last == "t") continue;
            const bool inArray = path.last().typeId() == QMetaType::Int;
            const QJsonValue orig = [&] { QJsonValue v = good; for (const auto& k : path) v = k.typeId() == QMetaType::Int ? v.toArray()[k.toInt()] : v.toObject()[k.toString()]; return v; }();
            // wrong type: replace with an object (never valid for a scalar) / with a string for containers
            const QJsonValue wrong = (orig.isObject() || orig.isArray()) ? QJsonValue(QStringLiteral("x")) : QJsonValue(QJsonObject{{"x", 1}});
            const QJsonObject mutated = mutate(good, path, 0, wrong).toObject();
            QVERIFY2(!ok(mutated), qPrintable("wrong type accepted at " + QVariant(path).toStringList().join('.')));
            if (!inArray && !optional.contains(last)) {
                const QJsonObject removed = mutate(good, path, 0, std::nullopt).toObject();
                QVERIFY2(!ok(removed), qPrintable("missing field accepted at " + QVariant(path).toStringList().join('.')));
            }
            if (orig.isDouble()) {
                const QJsonObject huge = mutate(good, path, 0, QJsonValue(1e300)).toObject();
                QVERIFY2(!ok(huge), qPrintable("absurd number accepted at " + QVariant(path).toStringList().join('.')));
                const QJsonObject frac = mutate(good, path, 0, QJsonValue(orig.toDouble() + 0.5)).toObject();
                QVERIFY2(!ok(frac), qPrintable("fraction accepted at " + QVariant(path).toStringList().join('.')));
            }
            ++checked;
        }
        QVERIFY(checked > 0);
    }
    void strictLimits() {
        QVERIFY(!parse(QByteArray("{\"t\":\"x\",\"p\":\"") + QByteArray(kMaxMessageBytes, 'a') + "\"}"));
        QVERIFY(!parseWelcome(welcome("p", "t", Profile{"p", QString(kMaxName + 1, 'n')}), nullptr));
        QVERIFY(!parseGarbage(garbage("m", "a", "b", 41, 1, 1)));
        QJsonObject cat = shopCatalog({{"s", "n", "weapon", "coins", 5, false}}); QVERIFY(!parseShopCatalog(cat));   // unknown kind
        Snap sn; sn.matchId = "m"; SnapPlayer sp; sp.playerId = "a"; sp.board = QByteArray(kBoardBytes, 0); sp.next = {8}; sn.players = {sp};
        QVERIFY(!parseSnap(snap(sn)));   // piece type 8 is not a piece
        QJsonObject ty{{"t", QJsonArray{}}}; QVERIFY(!parse(toBytes(ty)));
        QVERIFY(!parse("{\"t\":\"a\""));   // truncated
        QVERIFY(!parse("\xff\xfe"));
    }
    void framing() {
        FrameReader r;
        QByteArray stream = frame(p2pInput(1, 2)) + frame(p2pHash(60, 5));
        // feed byte by byte
        for (char c : stream.left(3)) r.append(QByteArray(1, c));
        QVERIFY(!r.next());
        r.append(stream.mid(3));
        auto a = r.next(); QVERIFY(a); QCOMPARE(typeOf(*a), QString("p2p_input"));
        auto b = r.next(); QVERIFY(b); QCOMPARE(typeOf(*b), QString("p2p_hash"));
        QVERIFY(!r.next());
        // malformed body skipped
        QByteArray junk = QByteArray::fromHex("00000003") + "abc";
        r.append(junk + frame(p2pEnd()));
        auto c = r.next(); QVERIFY(c); QCOMPARE(typeOf(*c), QString("p2p_end")); QCOMPARE(r.badFrames(), 1);
        // oversized
        r.append(QByteArray::fromHex("7fffffff"));
        QVERIFY(!r.next()); QVERIFY(r.overflow());
    }
};
QTEST_APPLESS_MAIN(TstProtocol)
#include "tst_protocol.moc"
