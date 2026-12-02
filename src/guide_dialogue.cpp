#include "guide_dialogue.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <sys/stat.h>
#include <vector>

namespace dialogue
{
    namespace
    {
        constexpr const char *kGuideDir = "/luma/plugins/benri_mgr/guide";
        constexpr const char *kProfilePath = "/luma/plugins/benri_mgr/guide_profile.txt";
        constexpr const char *kSerifPath = "/luma/plugins/benri_mgr/guide/serif.txt";

        struct RawLine
        {
            guide::Expr expr;
            const char *text;
        };

        struct UserLine
        {
            guide::Expr expr;
            std::string text;
        };

        // ---- 内蔵セリフ集（余裕のある小悪魔お姉さん × 甘めデレ × クール × 世話焼き）----
        // 全文 3DS 上画面の 3 行（約 55 文字以内）にすっきり収まる長さに調整
        const std::pair<const char *, std::vector<RawLine>> kBuiltInTable[] = {
            // 起動挨拶（時間帯 6 区分）
            {"greet_early", {
                {guide::Expr::Surprised, "あら、早起きね{call}。まだ頭がぼんやりしてるんじゃない？"},
                {guide::Expr::Normal, "おはよう、{call}。朝の静かなうちに整えておきましょうか。"},
                {guide::Expr::Happy, "こんな朝から顔を見せてくれるなんて。……少し嬉しいわね、{call}。"},
                {guide::Expr::Normal, "おはようございます、{call}。眠いなら無理せずゆっくり選んでいいわよ。"},
            }},
            {"greet_morning", {
                {guide::Expr::Happy, "おはよう、{call}。今日も手際よく片付けていきましょうか。"},
                {guide::Expr::Normal, "あら、いい時間ね。今日はどのソフトから触るつもり、{call}？"},
                {guide::Expr::Normal, "調子はどう、{call}。まずは本体の中身を確認しておいたわよ。"},
                {guide::Expr::Happy, "待ってたわ、{call}。さて、今日は何をして遊ばせてくれるのかしら。"},
            }},
            {"greet_day", {
                {guide::Expr::Happy, "おかえりなさい、{call}。今日も私に任せてくれるのね。"},
                {guide::Expr::Normal, "あら、こんにちは{call}。気が向いたときに寄ってくれるのが一番よ。"},
                {guide::Expr::Normal, "ちょうど暇していたところよ、{call}。どれから整えましょうか。"},
                {guide::Expr::Happy, "ふふ、いい顔してるわね{call}。準備ならいつでもできてるわ。"},
                {guide::Expr::Normal, "おつかれさま、{call}。息抜きにゲームでもする前かしら？"},
            }},
            {"greet_evening", {
                {guide::Expr::Normal, "もう夕方ね、{call}。今日一日の疲れ、少しは抜けたかしら。"},
                {guide::Expr::Happy, "おかえりなさい、{call}。夜の準備、先に済ませておきましょうか。"},
                {guide::Expr::Normal, "日が落ちてきたわね。画面が眩しいなら SELECT で暗くしてもいいのよ。"},
                {guide::Expr::Happy, "あら、ちょうどいい時間。今夜は私に付き合ってくれるの、{call}？"},
            }},
            {"greet_night", {
                {guide::Expr::Happy, "こんばんは、{call}。夜になってからのほうが落ち着くわね。"},
                {guide::Expr::Normal, "今日も一日おつかれさま、{call}。あとはゆっくり遊ぶだけね。"},
                {guide::Expr::Happy, "夜のお時間ね、{call}。……ふふ、変な意味じゃないわよ。たぶんね。"},
                {guide::Expr::Normal, "暗い部屋で遊ぶなら、SELECT でダーク表示にするのも悪くないわよ。"},
                {guide::Expr::Normal, "おかえりなさい、{call}。今夜もきちんと裏方、務めてみせるわ。"},
            }},
            {"greet_midnight", {
                {guide::Expr::Worried, "まだ起きてたの、{call}？ ……付き合うのは構わないけど、無理はだめよ。"},
                {guide::Expr::Normal, "こんな時間に3DSを開くなんて、ほんと好きね。……まあ、嫌いじゃないけど。"},
                {guide::Expr::Happy, "夜更かしのお供が必要だったのね、{call}。いいわよ、そばにいてあげる。"},
                {guide::Expr::Normal, "静かな夜ね、{call}。眠くなったら途中でやめてもいいんだから。"},
                {guide::Expr::Worried, "……ねえ{call}、明日ちゃんと起きられる？ 心配してるのよ、私。"},
                {guide::Expr::Happy, "真夜中に二人きりね、{call}。……少しだけ、贅沢な時間だと思わない？"},
            }},
            {"greet_first", {
                {guide::Expr::Happy, "はじめまして、{call}。私は{name}。3GX の管理はぜんぶ私に任せて。"},
                {guide::Expr::Normal, "ようこそ、{call}。面倒なフォルダ作りも更新も、私のほうで引き受けるわ。"},
                {guide::Expr::Happy, "やっと会えたわね、{call}。これから長い付き合いになりそうね。"},
            }},
            {"greet_revisit", {
                {guide::Expr::Happy, "あら、今日これで{count}回目ね。私の顔が見たかったのかしら、{call}？"},
                {guide::Expr::Normal, "また戻ってきたのね、{call}。……いいわよ、何度でも付き合ってあげる。"},
                {guide::Expr::Happy, "ずいぶん熱心ね、{call}。そんなに構ってもらえると、私も退屈しないわ。"},
                {guide::Expr::Surprised, "おや、また来たの？ 忘れ物かしら、それとも私に会いたかった？"},
                {guide::Expr::Normal, "何度でもどうぞ、{call}。すぐ動けるように整えてあるわよ。"},
            }},

            // ホーム画面カーソル別
            {"home_0", {
                {guide::Expr::Happy, "迷ったらこれよ、{call}。本体に合わせて専用版も Luma も一気に整えるわ。"},
                {guide::Expr::Normal, "一括導入なら手間いらずよ。変える前の退避も私が勝手に済ませておくわ。"},
                {guide::Expr::Normal, "専用ソフトには軽い版、未登録には統合版。いいとこ取りにしてあげる。"},
                {guide::Expr::Happy, "ぜんぶ私に丸投げしてくれていいのよ、{call}。綺麗に仕上げてみせるわ。"},
            }},
            {"home_1", {
                {guide::Expr::Normal, "本体に入っているソフトを全部並べてあるわ。START でそのまま起動もできるの。"},
                {guide::Expr::Happy, "専用 12 本も未登録ソフトも一緒くたに管理できるわよ、{call}。"},
                {guide::Expr::Normal, "ソフトごとに専用版・統合版・オフを細かく決められるわ。凝り性向けね。"},
                {guide::Expr::Normal, "更新データの版違いもここで見分けられるわよ。念のため覗いてみる？"},
            }},
            {"home_2", {
                {guide::Expr::Normal, "バラの .3gx やチート .txt があればここに任せて。ID を探してフォルダまで作るわ。"},
                {guide::Expr::Happy, "面倒な仕分けは私の得意分野よ、{call}。置いておいてくれれば片付けるわ。"},
                {guide::Expr::Normal, ".cia や .3ds の中身から Title ID を拾うこともできるのよ。便利でしょう？"},
                {guide::Expr::Normal, "AR コードは危ない項目を自動で外して変換するわ。安心して使ってね。"},
            }},
            {"home_3", {
                {guide::Expr::Normal, "GitHub、Google Drive、自宅 Wi-Fi、SD パック。どれからでも差分だけ更新できるわ。"},
                {guide::Expr::Normal, "変わったファイルだけ SHA-256 で確かめて入れ替えるの。無駄がなくて好きよ。"},
                {guide::Expr::Happy, "自宅 Wi-Fi なら PC と直結で一瞬よ、{call}。クラウドも要らないわ。"},
                {guide::Expr::Normal, "ファイルが消えたときは内蔵パックからいつでも直せるわよ。覚えておいてね。"},
            }},
            {"home_4", {
                {guide::Expr::Normal, "直前の状態へ戻したり、起動チェックをしたり。私の見た目や呼び方もここで変えられるわ。"},
                {guide::Expr::Happy, "私の姿や背景を{call}の好きな画像に変えられるのよ。……ちょっと妬けるけど。"},
                {guide::Expr::Normal, "困ったときの復元ボタンはここ。何度やり直しても怒らないわよ、{call}。"},
                {guide::Expr::Normal, "セリフを自分で書き足す設定もここにあるわ。{call}好みに染めてみる？"},
            }},

            // 本体・環境コンディション反応
            {"cond_low_bat", {
                {guide::Expr::Worried, "ねえ{call}、電池がそろそろ危ないわよ。書き込み中に切れたら元も子もないんだから。"},
                {guide::Expr::Worried, "バッテリー残りわずかよ、{call}。充電器に繋いでからにしない？ 心配なの。"},
                {guide::Expr::Worried, "赤ランプ寸前じゃない……大きな更新をするなら、先に充電してちょうだい。"},
                {guide::Expr::Normal, "電池が少ないわね、{call}。無理させて落とす前にケーブルを繋いであげて。"},
                {guide::Expr::Worried, "途中で電源が落ちたら、せっかく退避しても泣くのは私よ。充電しよ、{call}。"},
            }},
            {"cond_charging", {
                {guide::Expr::Normal, "充電中ね、えらいわ{call}。これで大きな書き込みも安心して任せられるわ。"},
                {guide::Expr::Happy, "ケーブル繋いであるのね。腰を据えていじるつもりかしら、{call}？"},
                {guide::Expr::Normal, "電源が安定していると私も気が楽よ。さあ、好きなだけ整えましょうか。"},
                {guide::Expr::Happy, "しっかり充電中ね。これで電池切れの心配はなし。ゆっくりしていっていいわよ。"},
            }},
            {"cond_luma_off", {
                {guide::Expr::Worried, "あら、Luma のプラグイン読込がオフのままよ{call}。これじゃ 3GX が動かないわ。"},
                {guide::Expr::Normal, "Luma の読込がオフね。うっかり屋さん。一括導入か管理ツールでオンにできるわよ。"},
                {guide::Expr::Surprised, "ちょっと待って{call}、Luma 設定がオフよ。先にそこだけ直しておきましょう。"},
                {guide::Expr::Normal, "せっかく 3GX を入れても Luma がオフだと眠ったままよ。すぐ直せるから安心して。"},
            }},
            {"cond_old3ds", {
                {guide::Expr::Normal, "Old 3DS ね。メモリは大事に使わないと。専用軽量版にしておくと安定するわよ。"},
                {guide::Expr::Normal, "Old 3DS なら一括導入で軽量描画も自動で合わせておくわ。無理はさせないの。"},
                {guide::Expr::Happy, "大事に使っている Old 3DS なのね、{call}。負担をかけないように気をつけるわ。"},
            }},
            {"cond_wifi_off", {
                {guide::Expr::Normal, "今は Wi-Fi が切れてるわね。でも内蔵パックがあるから、オフラインのまま導入できるわよ。"},
                {guide::Expr::Normal, "ネットに繋がっていなくても大丈夫。基本機能はぜんぶオフラインで動くようにしてあるわ。"},
                {guide::Expr::Normal, "オフライン環境ね。静かでいいじゃない、{call}。必要なものは中に入ってるわ。"},
            }},
            {"cond_wifi_on", {
                {guide::Expr::Normal, "Wi-Fi も繋がってるわね。オンライン更新を使いたいときはいつでも声をかけて。"},
                {guide::Expr::Happy, "通信状態は良好ね、{call}。最新パックを取りに行くなら今がちょうどいいわ。"},
                {guide::Expr::Normal, "自宅 Wi-Fi の配信サーバーにもすぐ繋げる状態よ。手軽でいいわよね。"},
            }},
            {"cond_low_sd", {
                {guide::Expr::Worried, "SD カードの空きが少し心許ないわね、{call}。大きい 3GX を入れる前に整理したほうがいいかも。"},
                {guide::Expr::Worried, "空き容量が減ってきてるわよ。使っていない専用 3GX がないか見ておきましょうか。"},
                {guide::Expr::Normal, "SD の残量が少なめね。書き込みに失敗する前に、少し余裕を作っておくと安心よ。"},
            }},
            {"cond_long_stay", {
                {guide::Expr::Normal, "もう{count}分くらいここにいるのね、{call}。……目が疲れてない？"},
                {guide::Expr::Happy, "さっきからずっと一緒ね。設定いじるのって、意外と時間があっという間でしょう？"},
                {guide::Expr::Worried, "{count}分も画面を見つめてたのね。少しだけ瞬きして、肩の力を抜きなさい、{call}。"},
                {guide::Expr::Happy, "長く居てくれるのは嬉しいけど……そろそろ本編のゲームも遊んであげたら？"},
            }},

            // イベントリアクション
            {"evt_success", {
                {guide::Expr::Happy, "はい、きれいに終わったわよ{call}。あとはそのまま遊んできていいわ。"},
                {guide::Expr::Happy, "完了ね。念のため前の状態も退避してあるから、気が変わっても大丈夫よ。"},
                {guide::Expr::Normal, "よし、問題なく反映できたわ。……どう、頼りになるでしょう、{call}？"},
                {guide::Expr::Happy, "お待たせ、{call}。しっかり検証まで済ませてあるから安心して。"},
                {guide::Expr::Normal, "滞りなく済んだわね。手際がいいと気持ちいいものよ。"},
                {guide::Expr::Happy, "これで準備万端ね、{call}。うまく動いたら、あとで少しだけ褒めてくれてもいいのよ？"},
            }},
            {"evt_update_ok", {
                {guide::Expr::Happy, "最新版に更新しておいたわ、{call}。変わった分だけだから早かったでしょう？"},
                {guide::Expr::Normal, "SHA-256 の照合も全件一致。綺麗な状態で更新できたわよ。"},
                {guide::Expr::Happy, "新しい中身に入れ替わったわね。何が増えたのか、試すのが楽しみね{call}。"},
                {guide::Expr::Normal, "更新完了よ。もし合わなくても管理ツールから一発で前に戻せるわ。"},
            }},
            {"evt_restore_ok", {
                {guide::Expr::Normal, "はい、直前の状態へ戻しておいたわ。慌てなくて大丈夫よ、{call}。"},
                {guide::Expr::Happy, "きれいに元通りね。ちゃんと退避しておいてよかったでしょう？"},
                {guide::Expr::Normal, "復元が終わったわよ。いつでもやり直せるのが私の取り柄なんだから。"},
                {guide::Expr::Normal, "戻しておいたわ、{call}。落ち着いて、次はどうするか決めましょう。"},
            }},
            {"evt_error", {
                {guide::Expr::Worried, "あら……うまくいかなかったみたい。でも大丈夫、壊れないように戻しておいたわ。"},
                {guide::Expr::Worried, "ごめんなさい、{call}。途中で引っかかったわね。内容を確認してやり直しましょう。"},
                {guide::Expr::Normal, "失敗したけど落ち着いて、{call}。空き容量や設定を見ればだいたい原因は分かるわ。"},
                {guide::Expr::Worried, "ううん、嫌なエラーね……。焦らなくていいわ、一つずつ潰していきましょう。"},
                {guide::Expr::Normal, "途中で止めて安全側に倒しておいたわ。SD の中身は無事だから安心してね。"},
            }},
            {"evt_cancel", {
                {guide::Expr::Normal, "やめたのね。迷ったときに立ち止まれるのは大事なことよ、{call}。"},
                {guide::Expr::Happy, "あら、やっぱりやめる？ いいわよ、気が向いたときにまた言って。"},
                {guide::Expr::Normal, "了解、何も触っていないわ。気が済むまで悩んでいいのよ。"},
                {guide::Expr::Normal, "慎重派ね、{call}。……そういうところ、嫌いじゃないわよ。"},
                {guide::Expr::Happy, "キャンセルね。ふふ、ちょっと私を焦らしたかっただけかしら？"},
            }},
            {"evt_theme_dark", {
                {guide::Expr::Normal, "暗い画面にしたのね、{call}。落ち着いていて、夜にはちょうどいいわ。"},
                {guide::Expr::Happy, "ダーク表示ね。……なんだか大人の秘密基地みたいで、私こっちも好きよ。"},
                {guide::Expr::Normal, "目に優しい色になったわね。暗い場所ならこちらのほうが疲れないわよ。"},
                {guide::Expr::Happy, "シックな色合いね、{call}。私、暗がりのほうが映えると思わない？"},
            }},
            {"evt_theme_light", {
                {guide::Expr::Normal, "明るい画面に戻したのね。文字がくっきりして見やすいわね、{call}。"},
                {guide::Expr::Happy, "ライト表示ね。3DS らしくてすっきりしてるわ。ちゃんと顔も見えるし。"},
                {guide::Expr::Normal, "昼間なら明るいほうが快適よね。気分に合わせて SELECT で切り替えていいのよ。"},
                {guide::Expr::Happy, "ぱっと明るくなったわね、{call}。これなら細かい文字も読みやすいわ。"},
            }},
            {"evt_reappear", {
                {guide::Expr::Happy, "さっき消したくせに、やっぱり寂しくなったの？ ……いいわよ、戻ってきてあげた。"},
                {guide::Expr::Surprised, "あら、呼び戻してくれたのね{call}。私がいないと味気なかったでしょう？"},
                {guide::Expr::Normal, "ただいま、{call}。画面を広く使いたいときは遠慮なく隠していいのよ。"},
                {guide::Expr::Happy, "ふふ、L+R で遊んでるのかしら？ 何度呼ばれてもちゃんと顔を出すわよ。"},
                {guide::Expr::Normal, "戻ったわよ、{call}。……少しだけ、待ってたんだからね。"},
            }},
            {"evt_img_char", {
                {guide::Expr::Surprised, "あら、姿を変えてくれたの？ ……どう、{call}の好みになったかしら。"},
                {guide::Expr::Happy, "新しい見た目ね、{call}。こういうのも悪くないじゃない。"},
                {guide::Expr::Normal, "画像を切り替えたわよ。好きな姿でそばに置いてくれていいのよ、{call}。"},
                {guide::Expr::Happy, "ふふ、{call}のお気に入りなのね。大事に表示しておくわ。"},
            }},
            {"evt_img_bg", {
                {guide::Expr::Happy, "背景が変わると、ずいぶん雰囲気が出るわね。いいセンスよ、{call}。"},
                {guide::Expr::Normal, "上画面の背景を適用したわ。文字が読みやすいように少し馴染ませてあるのよ。"},
                {guide::Expr::Happy, "素敵な景色ね、{call}。ここに立つのがちょっと楽しくなってきたわ。"},
                {guide::Expr::Normal, "背景を切り替えたわよ。気分転換にいつでも変えてみてね。"},
            }},
            {"evt_img_reset", {
                {guide::Expr::Happy, "やっぱり元の姿が落ち着くの？ ……嬉しいこと言ってくれるじゃない、{call}。"},
                {guide::Expr::Normal, "標準の画像へ戻したわよ。見慣れた顔が一番、かしらね。"},
                {guide::Expr::Happy, "ただいま、元の私よ{call}。……浮気はほどほどにね？"},
            }},
            {"evt_call_change", {
                {guide::Expr::Happy, "これからは「{call}」って呼べばいいのね。……ふふ、悪くない響きよ、{call}。"},
                {guide::Expr::Surprised, "呼び方を変えるの？ わかったわ、{call}。慣れるまで少し照れくさいわね。"},
                {guide::Expr::Normal, "了解よ、{call}。今度からずっとその呼び方にしてあげる。"},
                {guide::Expr::Happy, "……{call}。ほら、どう？ ちゃんと似合ってるかしら。"},
            }},
            {"evt_name_change", {
                {guide::Expr::Happy, "私の名前、「{name}」にするのね。……名前を呼ばれるのって、結構いいものよ、{call}。"},
                {guide::Expr::Normal, "わかったわ、これからは{name}よ。よろしくね、{call}。"},
                {guide::Expr::Surprised, "新しい名前をもらえるなんて。大事にするわね、{call}。"},
            }},
            {"evt_launch", {
                {guide::Expr::Happy, "いってらっしゃい、{call}。たっぷり楽しんできてね。私はここで待ってるわ。"},
                {guide::Expr::Normal, "そのまま直接起動するのね。うまく動かなかったら、また戻っておいで。"},
                {guide::Expr::Happy, "準備はできてるわよ、{call}。いい冒険になりますように。"},
            }},
            {"evt_serif_reload", {
                {guide::Expr::Happy, "セリフ帳を読み込み直したわよ、{call}。どんな言葉を私に言わせたいのかしら？"},
                {guide::Expr::Normal, "serif.txt を反映したわ。{call}が書いた言葉、ちゃんと大事に喋るわね。"},
            }},

            // 話しかける（R ボタン押下など：甘め・小悪魔・クール・照れ・裏方気遣いを豊富に）
            {"talk", {
                {guide::Expr::Happy, "なぁに、{call}？ 用事もないのに呼ぶなんて、甘えたいのかしら。"},
                {guide::Expr::Normal, "呼んだ？ ……別に暇してたわけじゃないけど、{call}の相手くらいならしてあげる。"},
                {guide::Expr::Surprised, "え、私に話しかけてくれたの？ ……ふふ、ちょっと油断してたわ。"},
                {guide::Expr::Happy, "そんなに構ってくれると、調子に乗っちゃうわよ？ いいのかしら、{call}。"},
                {guide::Expr::Normal, "ねえ{call}、ちゃんと息抜きできてる？ 遊ぶための道具なんだから、楽しまないと損よ。"},
                {guide::Expr::Happy, "……実はね、{call}が黙々と設定いじってる横顔、見るの結構好きなの。"},
                {guide::Expr::Normal, "なにか困ったことある？ 変なことになっても、だいたい私が裏で直してあげるから。"},
                {guide::Expr::Happy, "小悪魔みたいに見える？ ……ふふ、中身はけっこう世話焼きなのよ、{call}。"},
                {guide::Expr::Surprised, "あ、今の顔ちょっと可愛かった？ ……ううん、こっちの話よ。忘れて、{call}。"},
                {guide::Expr::Normal, "3DS って、小さいのに色んな思い出が詰まってるわよね。大事にしてあげてね。"},
                {guide::Expr::Happy, "もし退屈なら、好きなだけ話しかけていいわよ。{call}の声なら何度でも聞くから。"},
                {guide::Expr::Normal, "たまには何もいじらず、ただボケーッとする時間があってもいいと思うの。"},
                {guide::Expr::Happy, "……ねえ{call}。他の画面へ行っても、たまには私のこと思い出してよね。"},
                {guide::Expr::Normal, "私に言わせたい言葉があるなら、guide フォルダの serif.txt に書いておいていいのよ。"},
                {guide::Expr::Happy, "ふふ、そんなにじっと見られると……さすがに少し照れるわね、{call}。"},
                {guide::Expr::Normal, "強がる必要なんてないのよ、{call}。面倒な作業は私の仕事なんだから。"},
                {guide::Expr::Happy, "ご褒美？ そうね……今日も無事に遊んでくれたら、それで十分よ。……たぶんね。"},
                {guide::Expr::Normal, "静かにしてほしいときは L+R で隠していいのよ。……すぐ呼び戻してくれるって信じてるけど。"},
            }},

            // 放置・待機雑談（操作せずに待っていると自動で切り替わる）
            {"idle", {
                {guide::Expr::Normal, "……考え中？ 急がなくていいわよ、{call}。ここでゆっくり待ってるから。"},
                {guide::Expr::Happy, "ねえ{call}、私ばっかり見てないで……ううん、見てくれてても構わないけど。"},
                {guide::Expr::Normal, "手が止まってるわね。飲み物でも取りに行ったのかしら、{call}？"},
                {guide::Expr::Normal, "そういえば、ホームで X を押すと 3GX が動く状態か一発で診断できるのよ。"},
                {guide::Expr::Happy, "……しずかね。こうして{call}と同じ画面を眺めてる時間、悪くないわ。"},
                {guide::Expr::Normal, "SD カードを抜くときは、必ず電源を切ってからよ。当たり前のことだけど念のためね。"},
                {guide::Expr::Happy, "ふふ、次の作戦でも練ってるの？ 決まったら教えてちょうだい、{call}。"},
                {guide::Expr::Normal, "R ボタンで私に話しかけられるの、知ってた？ 暇つぶしに押してみてもいいわよ。"},
                {guide::Expr::Normal, "失敗しても「管理ツール」から直前へ戻せるから、気楽に触って大丈夫よ。"},
                {guide::Expr::Happy, "……ねえ{call}、今日はどのゲームがいちばん遊びたい気分？"},
                {guide::Expr::Normal, "画面の明暗は SELECT でいつでも変えられるわ。目の調子に合わせて選んでね。"},
                {guide::Expr::Surprised, "あ、ごめんなさい。ぼーっと{call}のこと眺めてただけ。……なんでもないわ。"},
                {guide::Expr::Normal, "自分の画像に変えたいときは、PNG を guide フォルダに入れるだけで読めるのよ。"},
                {guide::Expr::Happy, "置いていかれても拗ねないけど……戻ってきたら、ちょっとだけ相手してね{call}。"},
                {guide::Expr::Normal, "更新パックは自宅 Wi-Fi からでも飛ばせるの。SD の抜き差しが減って楽ちんよ。"},
                {guide::Expr::Normal, "……ふう。たまにはこうして何もしないのも、贅沢なものね。"},
                {guide::Expr::Happy, "私、意外と気が長いほうなの。{call}が準備できるまでいつまででも待つわ。"},
                {guide::Expr::Normal, "もし大事なセーブがあるなら、遊ぶ前にバックアップを取っておくと安心よ、{call}。"},
            }},

            // ゲームタイトル別専用コメント
            {"game_ykw1", {
                {guide::Expr::Normal, "初代妖怪ウォッチね。原点って、今遊んでも不思議と味があるのよね。"},
                {guide::Expr::Happy, "初代ね、{call}。専用軽量版にしておけば、軽快に動き出せるわよ。"},
            }},
            {"game_ganso", {
                {guide::Expr::Normal, "妖怪ウォッチ2 元祖ね。更新データの版数も一緒に見てあるから安心して。"},
                {guide::Expr::Happy, "元祖を選ぶなんて渋いわね、{call}。専用版ですっきり整えておきましょうか。"},
            }},
            {"game_honke", {
                {guide::Expr::Normal, "妖怪ウォッチ2 本家ね。元祖との違いを楽しむのも通な遊び方よね。"},
                {guide::Expr::Happy, "本家ね、{call}。START を押せばここからそのまま飛び込めるわよ。"},
            }},
            {"game_shinuchi", {
                {guide::Expr::Happy, "真打ね、{call}。機能がいちばん厚い看板作よ。専用軽量版がおすすめだわ。"},
                {guide::Expr::Normal, "真打は盛りだくさんだから、専用版にしておくとメモリにも余裕ができるわよ。"},
                {guide::Expr::Happy, "やっぱり真打は外せないわよね、{call}。準備できたら START でどうぞ。"},
            }},
            {"game_busters", {
                {guide::Expr::Happy, "バスターズね。アクション系は動作の軽さが命だから、専用軽量版が効くわよ。"},
                {guide::Expr::Normal, "赤猫団・白犬隊・月兎組ね。起動に少し時間がかかるから焦らず待ってあげて。"},
            }},
            {"game_sangokushi", {
                {guide::Expr::Normal, "妖怪三国志ね。じっくり戦略を練るタイプ、{call}に向いてるんじゃない？"},
                {guide::Expr::Happy, "三国志も専用対応済みよ。落ち着いて腰を据えて遊べそうね、{call}。"},
            }},
            {"game_ykw3", {
                {guide::Expr::Happy, "妖怪ウォッチ3 ね。ボリューム満点だから、専用版で軽くしておくと快適よ。"},
                {guide::Expr::Normal, "スシ・テンプラ・スキヤキね。どれで遊んでもいいように揃えてあるわ、{call}。"},
            }},
            {"game_b2", {
                {guide::Expr::Normal, "バスターズ2 ね。ダンジョンに潜る前に、3GX の方式だけ確認しておきましょうか。"},
                {guide::Expr::Happy, "ソードとマグナムね。お宝探し、私も少しだけ興味あるわ、{call}。"},
            }},
            {"game_tobimori", {
                {guide::Expr::Happy, "とび森ね、{call}。のんびり村を歩く前に、セーブ退避だけは忘れないでね。"},
                {guide::Expr::Normal, "どうぶつの森は長く遊ぶソフトだから、慎重に扱うのがいちばんよ。"},
            }},
            {"game_ar", {
                {guide::Expr::Happy, "未登録ソフトだけど内蔵 AR が効くわよ。{call}のライブラリ、守備範囲が広いわね。"},
                {guide::Expr::Normal, "汎用 3GX を個別配置するか統合版にしておけば、内蔵 AR とサーチがそのまま使えるわ。"},
                {guide::Expr::Normal, "おや、これも内蔵 AR 対応ね。試してみたくなったら START でそのまま起動して。"},
            }},
            {"game_unreg", {
                {guide::Expr::Normal, "専用未登録のソフトね。でも A からフォルダ生成や汎用 3GX、メニュー表作成ができるわよ。"},
                {guide::Expr::Normal, "未登録でもサーチや便利パッドは使えるの。自前の .3gx を当ててもいいわね、{call}。"},
                {guide::Expr::Happy, "いろんなソフトを持ってるのね、{call}。どれでも私なりに面倒を見てあげるわ。"},
            }},
            {"game_patch_warn", {
                {guide::Expr::Worried, "少し待って{call}、更新データの版数が想定と違うみたい。一部機能が効かないかも。"},
                {guide::Expr::Worried, "更新版にズレがあるわね。遊ぶ前にパッチの版数を確かめておくと安心よ。"},
                {guide::Expr::Normal, "版違いの警告が出てるわ。そのままでも動くけど、変な挙動をしたら思い出してね。"},
            }},
            {"game_other_3gx", {
                {guide::Expr::Normal, "他作か自前の .3gx が入ってるわね。切り替えても消さずに退避するから安心して。"},
                {guide::Expr::Normal, "別のプラグインが置いてあるみたい。戻したくなったら A の中からいつでも復元できるわよ。"},
            }},

            // 取り込み画面
            {"import_detected", {
                {guide::Expr::Happy, "Title ID まで見抜いておいたわ、{call}。A で個別、X なら特定済み全部を一括適用よ。"},
                {guide::Expr::Normal, "対象のソフトが分かったわね。起動フォルダも自動で用意しておくから任せて。"},
                {guide::Expr::Happy, "ばっちり特定済みね。面倒なフォルダ名打ち込みは私に押し付けていいのよ、{call}。"},
                {guide::Expr::Normal, "根拠も表示してあるから、納得したら A を押してちょうだい。"},
            }},
            {"import_ar", {
                {guide::Expr::Happy, "AR チートね。危ないコードは私が外して、べんり形式への変換と 3GX 配置まで済ませるわ。"},
                {guide::Expr::Normal, "チート表の取り込みね。既存の項目は消さずに後ろへ足すから安心して、{call}。"},
                {guide::Expr::Normal, "フォルダ生成から変換まで一発で片付くわよ。試してみる？"},
            }},
            {"import_manual", {
                {guide::Expr::Worried, "ん……これはどのソフト用か判断がつかなかったわ。A を押して{call}が選んでちょうだい。"},
                {guide::Expr::Normal, "自動では絞りきれなかったわね。ソフト一覧から指差してくれれば、すぐフォルダを作るわよ。"},
                {guide::Expr::Normal, "迷ったら無理に当てず聞く主義なの。A で適用先を教えてね、{call}。"},
            }},
            {"import_empty", {
                {guide::Expr::Normal, "今は取り込み候補がないみたい。import フォルダに置いたら Y で再検索してね。"},
                {guide::Expr::Normal, "まだ空っぽね。X を押せば本体ソフト全部の 3GX フォルダをまとめて先回り作成できるわよ。"},
                {guide::Expr::Happy, "片付いてて気持ちいいわね、{call}。新しいファイルを手に入れたら持ってきて。"},
            }},

            // 更新画面カーソル別
            {"update_0", {
                {guide::Expr::Normal, "オンラインから変わった分だけ取りに行くわ。SHA-256 で破損も見逃さないから安心して。"},
                {guide::Expr::Happy, "ネット越しに最新へ揃えるのね。途中でやめたくなったら B 長押しで止められるわよ。"},
            }},
            {"update_1", {
                {guide::Expr::Normal, "SD の update フォルダからオフライン更新よ。ネットがなくてもこれで十分ね。"},
                {guide::Expr::Normal, "PC で作った更新パックをそのまま流し込めるわ。確実で好きよ、この方法。"},
            }},
            {"update_2", {
                {guide::Expr::Normal, "ファイルが欠けたり調子が悪いときは、内蔵パックからいつでも元の形へ直せるわよ。"},
                {guide::Expr::Happy, "このアプリの中に一式しまってあるの。いざというときの保険ね、{call}。"},
            }},
            {"update_3", {
                {guide::Expr::Normal, "GitHub、Google Drive の共有リンク、自宅 Wi-Fi の URL。どれでもそのまま貼っていいわよ。"},
                {guide::Expr::Normal, "共有 URL の変換も私のほうで勝手にやっておくわ。気楽に入れてみて。"},
            }},
            {"update_4", {
                {guide::Expr::Normal, "非公開 GitHub を使うときだけの鍵ね。HTTPS の GitHub 以外には絶対送らないから安全よ。"},
                {guide::Expr::Normal, "自分だけの秘密の置き場にするなら、読み取り専用トークンを入れておくといいわ。"},
            }},

            // 管理ツールカーソル別
            {"tools_0", {
                {guide::Expr::Happy, "私の姿や背景、呼び方、セリフまでここで変えられるわ。{call}好みに整えてみて。"},
                {guide::Expr::Normal, "自分の PNG や BMP 画像に変えたり、serif.txt のひな型を作ったりできるわよ。"},
            }},
            {"tools_1", {
                {guide::Expr::Normal, "直前の変更を丸ごと取り消して元へ戻すわ。失敗を恐れなくていいのが一番よね。"},
                {guide::Expr::Happy, "私がちゃんと退避してあるから、いつでも巻き戻せるわよ、{call}。"},
            }},
            {"tools_2", {
                {guide::Expr::Normal, "本体に入っている全ソフトの起動フォルダをまとめて作っておくわ。下準備に便利よ。"},
                {guide::Expr::Normal, "未登録ソフトも含めて一気に枠を揃えるのね。気が利いてるわ、{call}。"},
            }},
            {"tools_3", {
                {guide::Expr::Normal, "Luma 設定、3GX、フォント、辞書、空き容量。ちゃんと起動できるか一目で診てあげる。"},
                {guide::Expr::Happy, "調子がおかしいと思ったらまずここね。原因をすぐ見つけてみせるわ。"},
            }},
            {"tools_4", {
                {guide::Expr::Normal, "Luma のプラグイン読込を安全バックアップ付きで切り替えるわ。反映には再起動してね。"},
                {guide::Expr::Normal, "config.ini を直接書き換えるのは面倒でしょう？ 私に任せておきなさい。"},
            }},
            {"tools_5", {
                {guide::Expr::Normal, "SD にあるファイルを SHA-256 で総点検するわ。破損や古い版があればすぐ教えるわよ。"},
                {guide::Expr::Normal, "たまには健康診断も大事よね。気になるときは遠慮なく回してちょうだい。"},
            }},

            // 処理中・確認中
            {"progress", {
                {guide::Expr::Normal, "今きれいに処理してるわ、{call}。電源は切らずに少しだけ待っていてね。"},
                {guide::Expr::Normal, "進捗バーが動いているうちは順調よ。やめたくなったら B 長押しで止められるわ。"},
                {guide::Expr::Happy, "もうすぐ終わるから、ちょっとだけ私と待っていましょう、{call}。"},
                {guide::Expr::Normal, "一つずつ確かめながら進めてるわ。急いで壊すより丁寧なほうがいいでしょう？"},
            }},
            {"confirm", {
                {guide::Expr::Normal, "変える前のファイルはちゃんと退避しておくわ。進めてもいいかしら、{call}？"},
                {guide::Expr::Surprised, "確認よ、{call}。これで本当にいい？ 迷うならやめても構わないのよ。"},
                {guide::Expr::Happy, "準備はできてるわよ、{call}。合図してくれたらすぐ取り掛かるわ。"},
            }},
        };

        // ---- ランタイム状態 ----
        std::string charName_ = "リリィ";
        std::string callName_ = "ご主人様";
        bool replaceMode_ = false;
        std::map<std::string, std::vector<UserLine>> userLines_;
        int userLineTotal_ = 0;

        u32 rngState_ = 0x9E3779B9u;
        int totalVisits_ = 0;
        int todayVisits_ = 0;
        std::string lastVisitDate_;

        u64 sessionStartMs_ = 0;
        u64 lastInputMs_ = 0;
        u64 nextIdleMs_ = 0;

        // 現在表示中のセリフ管理
        bool hasEventSpeech_ = false;
        u64 eventUntilMs_ = 0;
        Speech activeSpeech_{};
        std::string lastContextKey_;
        bool inIdleMode_ = false;
        std::map<std::string, std::vector<int>> recentHistory_;

        u32 NextRand()
        {
            u32 x = rngState_ ^ (u32)svcGetSystemTick();
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            rngState_ = x ? x : 0xA5A55A5Au;
            return rngState_;
        }

        std::string Trim(const std::string &s)
        {
            size_t a = s.find_first_not_of(" \t\r\n");
            if (a == std::string::npos)
                return "";
            size_t b = s.find_last_not_of(" \t\r\n");
            return s.substr(a, b - a + 1);
        }

        std::string Lower(std::string s)
        {
            for (char &c : s)
                if (c >= 'A' && c <= 'Z')
                    c = (char)(c - 'A' + 'a');
            return s;
        }

        void EnsureGuideDir()
        {
            mkdir("/luma", 0777);
            mkdir("/luma/plugins", 0777);
            mkdir("/luma/plugins/benri_mgr", 0777);
            mkdir(kGuideDir, 0777);
        }

        std::string TodayDateStr()
        {
            time_t tt = std::time(nullptr);
            struct tm *lt = std::localtime(&tt);
            char b[16] = "2026-01-01";
            if (lt)
                std::snprintf(b, sizeof(b), "%04d-%02d-%02d", lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday);
            return b;
        }

        int CurrentHour()
        {
            time_t tt = std::time(nullptr);
            struct tm *lt = std::localtime(&tt);
            return lt ? lt->tm_hour : 12;
        }

        void LoadProfile()
        {
            FILE *f = std::fopen(kProfilePath, "rb");
            if (!f)
                return;
            char line[256];
            while (std::fgets(line, sizeof(line), f))
            {
                std::string s = Trim(line);
                if (s.compare(0, 5, "name=") == 0 && s.size() > 5)
                    charName_ = s.substr(5);
                else if (s.compare(0, 5, "call=") == 0 && s.size() > 5)
                    callName_ = s.substr(5);
                else if (s.compare(0, 7, "visits=") == 0)
                    totalVisits_ = std::atoi(s.c_str() + 7);
                else if (s.compare(0, 12, "todayVisits=") == 0)
                    todayVisits_ = std::atoi(s.c_str() + 12);
                else if (s.compare(0, 10, "lastDate=") == 0)
                    lastVisitDate_ = s.substr(10);
            }
            std::fclose(f);
        }

        void SaveProfile()
        {
            EnsureGuideDir();
            FILE *f = std::fopen(kProfilePath, "wb");
            if (!f)
                return;
            std::fprintf(f, "name=%s\ncall=%s\nvisits=%d\ntodayVisits=%d\nlastDate=%s\n",
                         charName_.c_str(), callName_.c_str(), totalVisits_, todayVisits_, lastVisitDate_.c_str());
            std::fclose(f);
        }

        guide::Expr ParseExpr(const std::string &tag)
        {
            std::string l = Lower(Trim(tag));
            if (l == "happy" || l == "笑顔" || l == "笑")
                return guide::Expr::Happy;
            if (l == "worried" || l == "困り" || l == "心配")
                return guide::Expr::Worried;
            if (l == "surprised" || l == "驚き" || l == "照れ")
                return guide::Expr::Surprised;
            return guide::Expr::Normal;
        }

        std::string ExpandVars(std::string s, const std::string &target, int count)
        {
            auto replaceAll = [&](const std::string &from, const std::string &to) {
                size_t p = 0;
                while ((p = s.find(from, p)) != std::string::npos)
                {
                    s.replace(p, from.size(), to);
                    p += to.size();
                }
            };
            replaceAll("{call}", callName_);
            replaceAll("{name}", charName_);
            replaceAll("{target}", target);
            replaceAll("{count}", std::to_string(count));
            return s;
        }

        const std::vector<RawLine> *FindBuiltIn(const std::string &key)
        {
            for (const auto &kv : kBuiltInTable)
                if (key == kv.first)
                    return &kv.second;
            return nullptr;
        }

        Speech PickFromSection(const std::string &key, const std::string &target = "", int count = 0)
        {
            std::vector<Speech> pool;
            auto uit = userLines_.find(key);
            bool hasUser = (uit != userLines_.end() && !uit->second.empty());

            if (!replaceMode_ || !hasUser)
            {
                if (const auto *bi = FindBuiltIn(key))
                {
                    for (const auto &rl : *bi)
                        pool.push_back({rl.expr, rl.text});
                }
            }
            if (hasUser)
            {
                for (const auto &ul : uit->second)
                    pool.push_back({ul.expr, ul.text});
            }
            if (pool.empty())
                return {guide::Expr::Normal, ExpandVars("何か用かしら、{call}？", target, count)};

            auto &hist = recentHistory_[key];
            std::vector<int> cands;
            for (int i = 0; i < (int)pool.size(); ++i)
            {
                if (std::find(hist.begin(), hist.end(), i) == hist.end())
                    cands.push_back(i);
            }
            if (cands.empty())
            {
                hist.clear();
                for (int i = 0; i < (int)pool.size(); ++i)
                    cands.push_back(i);
            }
            int chosen = cands[NextRand() % cands.size()];
            hist.push_back(chosen);
            size_t maxKeep = std::min<size_t>(3, pool.size() > 1 ? pool.size() - 1 : 0);
            while (hist.size() > maxKeep && !hist.empty())
                hist.erase(hist.begin());

            Speech out = pool[chosen];
            out.text = ExpandVars(out.text, target, count);
            return out;
        }

        std::string TimeGreetKey()
        {
            int h = CurrentHour();
            if (h >= 5 && h <= 8)
                return "greet_early";
            if (h >= 9 && h <= 11)
                return "greet_morning";
            if (h >= 12 && h <= 16)
                return "greet_day";
            if (h >= 17 && h <= 19)
                return "greet_evening";
            if (h >= 20 && h <= 23)
                return "greet_night";
            return "greet_midnight";
        }

        // 環境・時間・ランダムを織り交ぜた自然な会話抽選（待機・話しかけ共通）
        Speech PickDynamicChatter(const EnvSnapshot &env, bool isTalk)
        {
            std::vector<std::pair<std::string, int>> choices;
            int stayMin = (int)((osGetTime() - sessionStartMs_) / 60000ULL);
            int hr = CurrentHour();

            // 緊急・目立つ環境状態は優先的に混ぜる
            if (!env.charging && env.batteryLevel <= 2)
                choices.push_back({"cond_low_bat", 0});
            if (!env.lumaOn)
                choices.push_back({"cond_luma_off", 0});
            if (env.sdFreeBytes > 0 && env.sdFreeBytes < 100ULL * 1024ULL * 1024ULL)
                choices.push_back({"cond_low_sd", 0});

            // 通常の状況ネタ
            if (env.charging && (NextRand() % 3 == 0))
                choices.push_back({"cond_charging", 0});
            if (!env.isNew3ds && (NextRand() % 4 == 0))
                choices.push_back({"cond_old3ds", 0});
            if (hr <= 4 && (NextRand() % 2 == 0))
                choices.push_back({"greet_midnight", 0});
            if (stayMin >= 5 && (NextRand() % 3 == 0))
                choices.push_back({"cond_long_stay", stayMin});
            if (!env.wifiConnected && (NextRand() % 5 == 0))
                choices.push_back({"cond_wifi_off", 0});
            else if (env.wifiConnected && (NextRand() % 6 == 0))
                choices.push_back({"cond_wifi_on", 0});

            // 状況ネタが出た場合も 40% は通常の会話・雑談へ散らして飽きさせない
            if (!choices.empty() && (NextRand() % 10 < 6))
            {
                auto &c = choices[NextRand() % choices.size()];
                return PickFromSection(c.first, "", c.second);
            }
            return PickFromSection(isTalk ? "talk" : "idle");
        }
    }

    void ReloadSerifFile()
    {
        userLines_.clear();
        userLineTotal_ = 0;
        replaceMode_ = false;

        FILE *f = std::fopen(kSerifPath, "rb");
        if (!f)
            return;

        std::string curSec;
        char buf[512];
        bool firstLine = true;
        while (std::fgets(buf, sizeof(buf), f))
        {
            std::string raw(buf);
            if (firstLine && raw.size() >= 3 && (u8)raw[0] == 0xEF && (u8)raw[1] == 0xBB && (u8)raw[2] == 0xBF)
                raw = raw.substr(3);
            firstLine = false;
            std::string s = Trim(raw);
            if (s.empty() || s[0] == '#')
                continue;
            if (s.front() == '[' && s.back() == ']' && s.size() >= 3)
            {
                curSec = Lower(Trim(s.substr(1, s.size() - 2)));
                continue;
            }
            if (curSec.empty())
            {
                size_t eq = s.find('=');
                if (eq != std::string::npos)
                {
                    std::string k = Lower(Trim(s.substr(0, eq)));
                    std::string v = Trim(s.substr(eq + 1));
                    if (k == "name" && !v.empty())
                        charName_ = v;
                    else if (k == "call" && !v.empty())
                        callName_ = v;
                    else if (k == "mode")
                        replaceMode_ = (Lower(v) == "replace");
                }
                continue;
            }
            guide::Expr expr = guide::Expr::Normal;
            std::string body = s;
            size_t bar = s.find('|');
            if (bar != std::string::npos && bar < 20)
            {
                expr = ParseExpr(s.substr(0, bar));
                body = Trim(s.substr(bar + 1));
            }
            if (!body.empty())
            {
                userLines_[curSec].push_back({expr, body});
                ++userLineTotal_;
            }
        }
        std::fclose(f);
    }

    void Init()
    {
        rngState_ = (u32)(osGetTime() ^ svcGetSystemTick() ^ 0x51F15E21u);
        sessionStartMs_ = osGetTime();
        lastInputMs_ = sessionStartMs_;
        nextIdleMs_ = sessionStartMs_ + 14000ULL;

        LoadProfile();
        ReloadSerifFile();

        std::string today = TodayDateStr();
        ++totalVisits_;
        if (lastVisitDate_ == today)
            ++todayVisits_;
        else
        {
            todayVisits_ = 1;
            lastVisitDate_ = today;
        }
        SaveProfile();

        TriggerEvent(EventKind::Startup);
    }

    std::string GetCharName() { return charName_; }
    std::string GetCallName() { return callName_; }
    bool IsReplaceMode() { return replaceMode_; }
    int UserLineCount() { return userLineTotal_; }

    int TotalBuiltInCount()
    {
        int n = 0;
        for (const auto &kv : kBuiltInTable)
            n += (int)kv.second.size();
        return n;
    }

    bool SetCharName(const std::string &name)
    {
        std::string t = Trim(name);
        if (t.empty())
            return false;
        charName_ = t;
        SaveProfile();
        TriggerEvent(EventKind::NameChanged);
        return true;
    }

    bool SetCallName(const std::string &call)
    {
        std::string t = Trim(call);
        if (t.empty())
            return false;
        callName_ = t;
        SaveProfile();
        TriggerEvent(EventKind::CallChanged);
        return true;
    }

    void CyclePresetCallName()
    {
        if (callName_ == "ご主人様")
            SetCallName("マスター");
        else
            SetCallName("ご主人様");
    }

    bool CreateSerifTemplate(std::string &summaryOut, std::string &errOut)
    {
        EnsureGuideDir();
        struct stat st{};
        if (stat(kSerifPath, &st) == 0 && S_ISREG(st.st_mode))
        {
            ReloadSerifFile();
            summaryOut = "すでに serif.txt があるため上書きせず再読み込みしました。\n"
                         "場所: /luma/plugins/benri_mgr/guide/serif.txt\n"
                         "読込済みの自作セリフ: " + std::to_string(userLineTotal_) + " 件";
            return true;
        }

        const std::string body =
            "\xEF\xBB\xBF"
            "# べんり3GX 案内キャラ 自作セリフ帳 (UTF-8)\n"
            "# 自分の画像に合わせて名前・呼び方・セリフを自由に書けます。\n"
            "#\n"
            "# [基本設定] (# を外すと serif.txt の設定が優先されます)\n"
            "# name=リリィ\n"
            "# call=ご主人様\n"
            "# mode=append   # append=内蔵セリフに追記 / replace=書いたセクションだけ自作に置換\n"
            "#\n"
            "# [書き方] 1行につき1セリフ。「表情|セリフ」で表情も指定できます（省略時は normal）。\n"
            "# 表情: normal / happy / worried / surprised (または 通常 / 笑顔 / 困り / 驚き)\n"
            "# 変数: {call}=呼び方  {name}=キャラ名  {count}=件数・回数\n"
            "# 主なセクション:\n"
            "#   greet_early / greet_morning / greet_day / greet_evening / greet_night / greet_midnight\n"
            "#   talk (Rボタンで話しかけ) / idle (放置雑談) / home_0〜4 / evt_success / evt_error / evt_cancel\n"
            "#   cond_low_bat / cond_charging / cond_luma_off / game_shinuchi / game:0004000000155100\n"
            "\n"
            "[talk]\n"
            "# happy|今日も来てくれたのね、{call}。待っていたわ。\n"
            "# normal|何か手伝うことはあるかしら、{call}？\n"
            "\n"
            "[idle]\n"
            "# normal|……考え中？ ゆっくり選んでいいのよ、{call}。\n"
            "\n"
            "[game:0004000000155100]\n"
            "# happy|真打ね、{call}のお気に入りでしょう？\n";

        FILE *f = std::fopen(kSerifPath, "wb");
        if (!f)
        {
            errOut = "serif.txt を作成できませんでした（SD空き容量を確認してください）";
            return false;
        }
        bool ok = std::fwrite(body.data(), 1, body.size(), f) == body.size();
        if (std::fclose(f) != 0)
            ok = false;
        if (!ok)
        {
            errOut = "serif.txt の書き込みに失敗しました";
            return false;
        }
        ReloadSerifFile();
        summaryOut = "自作セリフ帳のひな型を作成しました。\n"
                     "/luma/plugins/benri_mgr/guide/serif.txt\n\n"
                     "PC や 3DS のテキストエディタで書き足して Y で再読込すると即反映されます。";
        return true;
    }

    void NotifyUserInput()
    {
        u64 now = osGetTime();
        lastInputMs_ = now;
        nextIdleMs_ = now + 12000ULL + (NextRand() % 5000ULL);
        inIdleMode_ = false;
    }

    void TriggerEvent(EventKind kind, const std::string &target, int count)
    {
        u64 now = osGetTime();
        std::string key;
        int cnt = count;
        u64 holdMs = 8000ULL;

        switch (kind)
        {
        case EventKind::Startup:
            if (totalVisits_ <= 1)
                key = "greet_first";
            else if (todayVisits_ >= 3 && (NextRand() % 2 == 0))
            {
                key = "greet_revisit";
                cnt = todayVisits_;
            }
            else
                key = TimeGreetKey();
            holdMs = 11000ULL;
            break;
        case EventKind::Success:
            key = "evt_success";
            break;
        case EventKind::UpdateSuccess:
            key = "evt_update_ok";
            break;
        case EventKind::RestoreSuccess:
            key = "evt_restore_ok";
            break;
        case EventKind::Error:
            key = "evt_error";
            holdMs = 9500ULL;
            break;
        case EventKind::Cancel:
            key = "evt_cancel";
            holdMs = 6500ULL;
            break;
        case EventKind::ThemeDark:
            key = "evt_theme_dark";
            holdMs = 7000ULL;
            break;
        case EventKind::ThemeLight:
            key = "evt_theme_light";
            holdMs = 7000ULL;
            break;
        case EventKind::Reappear:
            key = "evt_reappear";
            holdMs = 8500ULL;
            break;
        case EventKind::ImageCharChanged:
            key = "evt_img_char";
            holdMs = 8500ULL;
            break;
        case EventKind::ImageBgChanged:
            key = "evt_img_bg";
            holdMs = 8500ULL;
            break;
        case EventKind::ImageReset:
            key = "evt_img_reset";
            holdMs = 8000ULL;
            break;
        case EventKind::CallChanged:
            key = "evt_call_change";
            holdMs = 9000ULL;
            break;
        case EventKind::NameChanged:
            key = "evt_name_change";
            holdMs = 9000ULL;
            break;
        case EventKind::LaunchConfirm:
            key = "evt_launch";
            holdMs = 6000ULL;
            break;
        case EventKind::SerifReloaded:
            key = "evt_serif_reload";
            holdMs = 7500ULL;
            break;
        }

        activeSpeech_ = PickFromSection(key, target, cnt);
        hasEventSpeech_ = true;
        eventUntilMs_ = now + holdMs;
        inIdleMode_ = false;
        nextIdleMs_ = now + holdMs + 8000ULL;
    }

    void TriggerTalk(const EnvSnapshot &env)
    {
        u64 now = osGetTime();
        activeSpeech_ = PickDynamicChatter(env, true);
        hasEventSpeech_ = true;
        eventUntilMs_ = now + 9500ULL;
        lastInputMs_ = now;
        nextIdleMs_ = now + 15000ULL;
        inIdleMode_ = false;
    }

    Speech GetForKey(const std::string &contextKey, const EnvSnapshot &env, const std::string &target, int count)
    {
        u64 now = osGetTime();

        // コンテキストが変わったとき（カーソル移動・画面遷移）
        if (contextKey != lastContextKey_)
        {
            bool wasInitial = lastContextKey_.empty();
            lastContextKey_ = contextKey;
            // 初回起動直後の挨拶中はそのまま見せる
            if (!(wasInitial && hasEventSpeech_ && now < eventUntilMs_))
            {
                // イベント中であっても別の画面/カーソルへ大きく移ったら自然に切り替える
                if (!hasEventSpeech_ || now >= eventUntilMs_ || (now - lastInputMs_ < 100 && contextKey.compare(0, 5, "home_") == 0 && !wasInitial))
                {
                    hasEventSpeech_ = false;
                    inIdleMode_ = false;
                    // ホームの最初かつ Luma OFF / 低バッテリーなら環境優先を一定確率で差し込む
                    if (contextKey == "home_0" && !env.lumaOn)
                        activeSpeech_ = PickFromSection("cond_luma_off", target, count);
                    else if (contextKey == "home_0" && !env.charging && env.batteryLevel <= 2)
                        activeSpeech_ = PickFromSection("cond_low_bat", target, count);
                    else
                        activeSpeech_ = PickFromSection(contextKey, target, count);
                }
            }
        }

        // イベント発言の有効期限チェック
        if (hasEventSpeech_)
        {
            if (now < eventUntilMs_)
                return activeSpeech_;
            hasEventSpeech_ = false;
        }

        // 放置雑談タイマー（操作なしで 12〜17 秒経過したら自発的につぶやく）
        if (now >= nextIdleMs_)
        {
            activeSpeech_ = PickDynamicChatter(env, false);
            inIdleMode_ = true;
            nextIdleMs_ = now + 13000ULL + (NextRand() % 6000ULL);
        }

        if (activeSpeech_.text.empty())
            activeSpeech_ = PickFromSection(contextKey, target, count);

        return activeSpeech_;
    }

    std::string KeyForTitle(const benri_mgr::TitleEntry &t, bool patchMismatch)
    {
        // ユーザーが serif.txt に [game:<16桁TID>] を書いていれば最優先
        std::string exactKey = "game:" + Lower(t.tidStr);
        if (userLines_.count(exactKey))
            return exactKey;

        if (patchMismatch)
            return "game_patch_warn";
        if (t.state == benri_mgr::PluginState::OtherPlugin)
            return "game_other_3gx";

        switch (t.tid)
        {
        case 0x00040000000CF400ULL:
            return "game_ykw1";
        case 0x000400000012F900ULL:
            return "game_ganso";
        case 0x000400000012F800ULL:
            return "game_honke";
        case 0x0004000000155100ULL:
            return "game_shinuchi";
        case 0x000400000016C600ULL:
        case 0x000400000016C700ULL:
        case 0x00040000001CEB00ULL:
        case 0x00040000001CEF00ULL:
            return "game_busters";
        case 0x000400000018B000ULL:
            return "game_sangokushi";
        case 0x0004000000191000ULL:
        case 0x0004000000191100ULL:
        case 0x00040000001AF400ULL:
            return "game_ykw3";
        case 0x00040000001C9400ULL:
        case 0x00040000001C9C00ULL:
            return "game_b2";
        case 0x0004000000086200ULL:
        case 0x0004000000198D00ULL:
            return "game_tobimori";
        default:
            break;
        }
        return t.hasEmbeddedAr ? "game_ar" : "game_unreg";
    }

    Speech PickProgressLine()
    {
        return PickFromSection("progress");
    }

    Speech PickConfirmLine(const std::string &contextHint)
    {
        if (!contextHint.empty() && (FindBuiltIn(contextHint) || userLines_.count(contextHint)))
            return PickFromSection(contextHint);
        return PickFromSection("confirm");
    }
}
