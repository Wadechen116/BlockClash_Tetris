-- zh-TW is maintained in catalog.name/description, never duplicated in this table.
CREATE TABLE catalog_localizations (
  sku varchar(64) NOT NULL REFERENCES catalog(sku),
  locale varchar(5) NOT NULL CHECK (locale IN ('zh-CN','en','th','vi','ja','ko','ru')),
  name varchar(96) NOT NULL CHECK (char_length(name) BETWEEN 1 AND 96 AND btrim(name)<>''),
  description text NOT NULL CHECK (char_length(description)<=4096),
  PRIMARY KEY(sku,locale)
);
-- Optional reviewed seed translations may be appended here before this migration is released.
-- Missing languages remain absent; runtime fallback belongs to the native presentation layer.

-- Initial Claude-authored draft reviewed for effect direction; native-language copy review
-- is still required for th/vi/ja/ko/ru. Base zh-TW catalog fields are never overwritten here.
INSERT INTO catalog_localizations(sku,locale,name,description)
SELECT seed.sku,seed.locale,seed.name,seed.description FROM (VALUES
  ('neon', 'zh-CN', '霓光竞技场', '青紫霓光棋盘主题。'),
  ('neon', 'en', 'Neon Arena', 'A cyan-and-violet neon board theme.'),
  ('neon', 'th', 'สนามนีออน', 'ธีมกระดานแสงนีออนสีฟ้าอมม่วง'),
  ('neon', 'vi', 'Đấu trường Neon', 'Giao diện bàn chơi ánh neon xanh tím.'),
  ('neon', 'ja', 'ネオンアリーナ', 'シアンとバイオレットのネオンが輝く盤面テーマ。'),
  ('neon', 'ko', '네온 아레나', '청록과 보랏빛 네온의 보드 테마.'),
  ('neon', 'ru', 'Неоновая арена', 'Тема поля в бирюзово-фиолетовых неоновых тонах.'),
  ('ocean', 'zh-CN', '深海脉冲', '沉静海蓝棋盘主题。'),
  ('ocean', 'en', 'Deep Sea Pulse', 'A calm ocean-blue board theme.'),
  ('ocean', 'th', 'ชีพจรใต้สมุทร', 'ธีมกระดานสีฟ้าทะเลที่สงบนิ่ง'),
  ('ocean', 'vi', 'Nhịp đập đại dương', 'Giao diện bàn chơi xanh biển tĩnh lặng.'),
  ('ocean', 'ja', 'ディープシー・パルス', '静かな深海ブルーの盤面テーマ。'),
  ('ocean', 'ko', '심해의 맥동', '차분한 바다빛 파랑의 보드 테마.'),
  ('ocean', 'ru', 'Пульс глубин', 'Спокойная тема поля в цвете морской волны.'),
  ('sunset', 'zh-CN', '落日熔金', '暖橙与金色棋盘主题。'),
  ('sunset', 'en', 'Molten Sunset', 'A warm orange-and-gold board theme.'),
  ('sunset', 'th', 'อาทิตย์อัสดงสีทอง', 'ธีมกระดานโทนส้มอบอุ่นและสีทอง'),
  ('sunset', 'vi', 'Hoàng hôn rực vàng', 'Giao diện bàn chơi tông cam ấm và vàng kim.'),
  ('sunset', 'ja', 'サンセット・ゴールド', '温かなオレンジとゴールドの盤面テーマ。'),
  ('sunset', 'ko', '황금빛 노을', '따뜻한 주황과 금빛의 보드 테마.'),
  ('sunset', 'ru', 'Золотой закат', 'Тёплая тема поля в оранжевых и золотых тонах.'),
  ('item_haste', 'zh-CN', '疾速核心', '让对手方块下落加速，效果由对战规则版本决定。'),
  ('item_haste', 'en', 'Haste Core', 'Makes your opponent''s pieces fall faster. Exact effect follows the match rules version.'),
  ('item_haste', 'th', 'แกนเร่งความเร็ว', 'ทำให้บล็อกของคู่แข่งตกเร็วขึ้น ผลลัพธ์เป็นไปตามเวอร์ชันกติกาการแข่งขัน'),
  ('item_haste', 'vi', 'Lõi Tăng Tốc', 'Khiến khối của đối thủ rơi nhanh hơn. Hiệu ứng cụ thể theo phiên bản luật trận đấu.'),
  ('item_haste', 'ja', 'ヘイストコア', '相手のブロックの落下を速めます。効果は対戦ルールのバージョンに従います。'),
  ('item_haste', 'ko', '가속 코어', '상대 블록의 낙하 속도를 높입니다. 정확한 효과는 대전 규칙 버전을 따릅니다.'),
  ('item_haste', 'ru', 'Ядро ускорения', 'Ускоряет падение фигур соперника. Точный эффект зависит от версии правил матча.'),
  ('item_slow', 'zh-CN', '缓降场', '暂时减缓自己的方块下落，提升操作余裕。'),
  ('item_slow', 'en', 'Slowfall Field', 'Temporarily slows your own pieces, giving you more time to place them.'),
  ('item_slow', 'th', 'สนามชะลอ', 'ชะลอการตกของบล็อกตัวเองชั่วคราว เพื่อให้มีเวลาวางมากขึ้น'),
  ('item_slow', 'vi', 'Trường Rơi Chậm', 'Tạm thời làm khối của bạn rơi chậm lại để có thêm thời gian xếp.'),
  ('item_slow', 'ja', 'スローフィールド', '一時的に自分のブロックの落下を遅くし、操作に余裕を作ります。'),
  ('item_slow', 'ko', '감속 필드', '잠시 내 블록의 낙하를 늦춰 조작할 여유를 줍니다.'),
  ('item_slow', 'ru', 'Поле замедления', 'Временно замедляет падение ваших фигур, давая больше времени на ход.'),
  ('item_obscure', 'zh-CN', '迷雾屏障', '暂时遮蔽对手的下一个方块预览。'),
  ('item_obscure', 'en', 'Fog Veil', 'Temporarily hides your opponent''s next-piece preview.'),
  ('item_obscure', 'th', 'ม่านหมอก', 'บดบังการแสดงบล็อกถัดไปของคู่แข่งชั่วคราว'),
  ('item_obscure', 'vi', 'Màn Sương Mù', 'Tạm thời che phần xem trước khối tiếp theo của đối thủ.'),
  ('item_obscure', 'ja', 'フォグヴェール', '一時的に相手のネクスト表示を隠します。'),
  ('item_obscure', 'ko', '안개 장막', '잠시 상대의 다음 블록 미리보기를 가립니다.'),
  ('item_obscure', 'ru', 'Завеса тумана', 'Временно скрывает у соперника предпросмотр следующих фигур.')
) AS seed(sku,locale,name,description) JOIN catalog c ON c.sku=seed.sku
WHERE true ON CONFLICT(sku,locale) DO NOTHING;
