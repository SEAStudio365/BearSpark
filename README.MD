# 熊熊注音 BearSpark

[![Buy Me a Coffee](https://img.shields.io/badge/Buy%20Me%20a%20Coffee-support-ffdd00?logo=buy-me-a-coffee&logoColor=black)](https://buymeacoffee.com/coolfish52)

<img width="256" height="256" alt="熊熊注音" src="Docs/images/bearspark-icon.png" />

一套給 macOS 用的注音輸入法，免費開源。

熊熊注音改作自 [千秋輸入法 ChiaKey](https://github.com/chiakich/ChiaKey)，2.0 起以千秋輸入法 2.0 為基礎。千秋輸入法延續了 Yahoo! 奇摩輸入法的打字手感，熊熊注音在這個基礎上，把選字窗改得更像 macOS 內建注音，再補上幾個日常打字會用到的功能：不切換就能打英文、Emoji 候選、拆字組字。

## 跟千秋輸入法哪裡不一樣

- **接近系統原生的選字窗**：樣式和大小貼近 macOS 內建注音。一排顯示 9 個候選字，按 <kbd>↓</kbd> 或點右邊的 ⌄ 往上展開成大選字窗（一排 6 個），在第一排按 <kbd>↑</kbd> 收回。候選字少於 9 個時不會展開。
- **滑鼠點選候選字**：直接點就能選，不需要開「輔助使用」之類的權限。
- **不切換也能打英文**：中文打到一半直接打英文單字，不用先切到英文模式。在偏好設定勾選「不切換也能打英文（中英混打）」。注音還沒打聲調就按 Enter，送出的是打的字母（`g` 不會變成「師」）。英文剛好拼成注音時（例如 `ai` 按空白打出「摸」），直接按 <kbd>Tab</kbd> 就會換回原本打的英文（還沒按空白、只顯示 ㄇㄛ 時也可以），再按一次換成注音、再按一次換回中文字，接著按 Enter 或繼續打字就確定。也可以按 ↓ 叫出選字窗，從候選字下面的小方塊選。
- **數字照打**：開了中英混打之後，<kbd>3</kbd> <kbd>4</kbd> <kbd>6</kbd> <kbd>7</kbd> 單獨按就是數字，不會變成聲調符號；數字後面可以直接接中文，例如打 `3x.6` 就是「3樓」。數字剛好拼成注音時（例如 `204` 打出「但」），按 <kbd>Tab</kbd> 就換回 204，再按一次換成注音，再按一次回到原本的字。一整串數字被拆成好幾個字也一樣（`204204` 打出「淡淡」），按一次 <kbd>Tab</kbd> 整段換回來。

  <img width="720" alt="按 Tab 把打成中文字的數字換回來" src="Docs/images/tab-tutorial.gif" />

- **英文單字後面直接接中文**：開了中英混打之後，英文單字打完不用按空白，直接接著打注音，例如 `iphone283` 就是「iphone打」。靠內建的英文詞表（[SCOWL](http://wordlist.aspell.net/)，再加上 ChatGPT、YouTube、Dcard 這類科技、品牌詞）判斷哪一段是英文。`room4` 這種英文接數字的打法會照原樣保留。
- **英文單字後面直接接中文**也支援大寫：`Zoom` 接「會」、`Google` 接「工」都會自動拆開；`AI`、`M3` 這類全大寫縮寫照舊。
- **中英數之間自動空格**：中文跟英文、數字之間自動補一個半形空格，像「這個 github 還蠻不錯用的」「我有 3 台」。數字接年、月、日、時、分不加空格（12月17日）。偏好設定可以關掉。
- **不顯示簡體字**：打開後，只有簡體中文才用的字（发、这）不會出現在選字清單，也不會被自動選進句子；「后」「里」這類繁簡共用字，以及台灣常用的「群」「床」「秘」「庄」照樣保留。預設關閉。
- **右括號自動配對**：打了【再按 <kbd>]</kbd>，出現的是】而不是」；巢狀括號也會由內往外配對。這次自動配對不會被記住，下次單按 <kbd>]</kbd> 還是」。偏好設定可以關掉「右括號自動配對」。
- **按住按鍵不重複輸入**：手停在鍵盤上想下一句時，按住的鍵只會打出一次。Backspace、Delete、方向鍵照樣可以按住連續作用。偏好設定「一般」頁可以關掉。
- **Option 加數字直接打數字**：按住 <kbd>Option</kbd> 按上排數字鍵一定是數字，不會變成注音。

- **Emoji 候選**：打「貓」「愛心」「生日」這類詞，候選字裡會出現對應的 Emoji。在偏好設定勾選「候選字顯示 emoji」。
- **注音本身也是候選**：注音符號放在候選字下面的小方塊，翻到哪一頁都在（展開成大選字窗時不顯示）。需要打出注音時按 <kbd>Tab</kbd> 或直接點。嫌選字窗變高的話，可以在偏好設定取消「選字窗顯示 Tab 切換列」：英文和注音就不顯示在選字窗裡，按 <kbd>Tab</kbd> 會直接在打字的地方依序換成英文、注音，再換回原本的字。
- **拆字組字**：依筆順打出部件再叫出選字窗，就能組出整個字，例如「水水水」→ 淼、「木木木」→ 森、「日月」→ 明。
- **擴充區罕用字**：在偏好設定勾選「顯示擴充 B 區以後的罕用字」，詞庫沒收的罕用字也能用注音打出來，例如打 ㄗㄞ 會出現 𢦏，排在同音字後面。需要另外安裝收有這些字的字型才看得到，例如數位發展部的[全字庫字型](https://data.gov.tw/dataset/5961)。
- **聯想詞**：選完字後出現的聯想詞，可以用滑鼠點，也能展開成大選字窗。
- **macOS 風格的通知**：切換模式時的提示改成系統通知的樣式，在新版 macOS 上是透明玻璃效果。
- **自訂詞優先**：在詞彙編輯器加的詞，打字時會直接選它，也排在候選字第一個。偏好設定「注音」頁可以關掉，關掉後自訂詞要跟詞庫裡的詞比分數。
- **更省記憶體**：英文詞表和組字表用精簡的方式存放，Emoji 和簡體字清單要等開關打開才讀取，佔用的記憶體不到 1.x 的一半。

## 下載安裝

到 [GitHub Releases](https://github.com/SEAStudio365/BearSpark/releases) 下載最新的 `.pkg` 安裝檔。

安裝包會裝到目前使用者的 `~/Library/Input Methods`，不需要管理員權限。第一次安裝完要**登出再登入**，之後到「系統設定 > 鍵盤 > 文字輸入 > 編輯 > +」，選「繁體中文 > 熊熊注音」加入。


### 解除安裝

在「熊熊注音偏好設定」的「更新」分頁按「移除熊熊注音…」。預設會保留自訂詞與設定，勾選「同時刪除使用者自訂詞與設定」則全部清除。


### 從 1.x 升級

直接安裝新版即可，設定和自訂詞照常沿用。2.0 改用新的 V2 詞庫，舊詞庫會在這台 Mac 上不再有 1.x 版之後自動移除。

## 從千秋輸入法繼承的功能

這些功能來自千秋輸入法，熊熊注音照樣保留：

- **從 Yahoo! 奇摩輸入法搬家**：在偏好設定的「詞彙管理」按「匯入 Yahoo! 奇摩輸入法資料…」，把自訂詞和選字記錄帶過來。舊版程式必須還能執行（M 系列晶片需要 Rosetta 2）。
- **匯入 .cin 表格**：在偏好設定的「自訂輸入法」按 + 匯入倉頡、行列、大易、粵拼等 `.cin` 表格。表格存在 `~/Library/Application Support/BearSpark/DataTables/Generic/`。
- **倉頡、簡易**等內建輸入法，以及詞彙編輯器。
- **千秋輸入法 2.0 的選項**：智慧學習（選過的字下次排前面，可關掉）、候選字大小、先按 <kbd>`</kbd> 再按標點鍵打出全形標點、顯示聯想詞時空白鍵直接輸出空格。
- **密碼欄位提醒**：其他 App 的密碼欄位讓 macOS 鎖住第三方輸入法時，會跳通知說明原因；登入後安全輸入沒被關掉時，會提示登出再登入。

熊熊注音的設定與自訂詞存在 `~/Library/Application Support/BearSpark`，跟千秋輸入法分開，兩套可以同時安裝。

## 詞庫

熊熊注音 2.0 使用 [千秋輸入法綜合詞庫 V2](https://github.com/chiakich/ChiaKey-Lexicon-V2)：從政府新聞稿、立法院公報、裁判書、PTT、維基百科等真實文本計數建成的語言模型，選字品質主要來自這裡。詞庫會自動更新，每個版本都經過千秋的金鑰驗證簽章才會啟用。詞庫資料的授權見詞庫專案（本專案新建的資料為 CC BY 4.0，取自其他專案的依各來源授權）。

1.x 版用的是 [千秋輸入法綜合詞庫](https://github.com/chiakich/ChiaKey-Lexicon)（CC BY-NC 4.0）。

遇到缺詞或選錯字，屬於詞庫的問題，請到 [ChiaKey-Lexicon-V2](https://github.com/chiakich/ChiaKey-Lexicon-V2/issues) 回報。
輸入法本身的問題（打不出字、當掉、選字窗異常）請到 [這裡回報](https://github.com/SEAStudio365/BearSpark/issues/new/choose)。

## 隱私

打字完全離線。熊熊注音只會在檢查更新時連線：詞庫更新連到千秋的 CDN（cdn.chiaki.ch）與 GitHub，程式更新連到 GitHub。不會送出你打的字、自訂詞或學習記錄。

## 致謝與授權

熊熊注音站在這些專案的肩膀上：

- [千秋輸入法 ChiaKey](https://github.com/chiakich/ChiaKey)：涼風千秋 Chiaki.C 的 Yahoo! 奇摩輸入法復興專案，熊熊注音的直接上游
- [Yahoo! KeyKey](https://github.com/YahooArchive/KeyKey) 與 [OpenVanilla](https://openvanilla.org/)：輸入法引擎的起源
- [vChewing 唯音輸入法](https://github.com/vChewing/vChewing-macOS)：選字窗樣式與中英混打的參考
- [Unicode CLDR](https://cldr.unicode.org/)：Emoji 的中文關鍵字（Unicode License v3）
- [Unicode Unihan](https://www.unicode.org/charts/unihan.html)：擴充區罕用字的讀音（Unicode License v3）
- [SCOWL](http://wordlist.aspell.net/)（Kevin Atkinson 等人）：中英混打用的英文詞表
- [OpenCC](https://github.com/BYVoid/OpenCC)（Carbo Kuo 等人，Apache 2.0）：「不顯示簡體字」用的繁簡對照

原始碼依 BSD-style 授權釋出，詳見 [LICENSE](LICENSE)。熊熊注音不是 Yahoo! 或千秋輸入法的官方產品，未受其贊助、認可或背書。

由 [SEAStudio](https://github.com/SEAStudio365) 製作。

---

**關鍵字：** macOS 注音輸入法、Mac 注音、Yahoo 奇摩輸入法替代、千秋輸入法、中英混打、注音 Emoji、拆字輸入、開源輸入法、臺灣輸入法
