# -*- coding: utf-8 -*-
"""Generate the bundled sample e-books (EPUB / MOBI / TXT / FB2 / MD / PDF / DOCX / CBZ).

Covers, the sample PDF, and CBZ pages are rendered by the Qt helper `moread_sample_tools`
so the demo library doubles as an end-to-end test of every parser.
"""
import argparse
import base64
import html
import os
import shutil
import struct
import subprocess
import tempfile
import zipfile
from pathlib import Path
from xml.sax.saxutils import escape as xml_escape

ROOT = Path(__file__).resolve().parent.parent


# --------------------------------------------------------------------------------------
# Original sample texts
# --------------------------------------------------------------------------------------

SHANHAI = {
    "title": "山海小记",
    "author": "林砚",
    "desc": "四时山海，草木与人情。一本写给日常的温柔札记。",
    "chapters": [
        ("潮声醒来之前", "hzYI7QmMKeY", [
            ("p", "天还没有亮透的时候，海是灰蓝色的，像一方被清水洗过许多遍的旧砚。远处的礁石只露出一个模糊的轮廓，潮水一遍遍漫上来，又退回去，把夜里积下的脚印轻轻抹平。"),
            ("p", "我坐在堤岸的石阶上，等第一缕光从云层后面翻过来。风里有盐和青草混在一起的气味，卖早点的阿婆推着小车从巷口出来，铁皮车轮在石板路上发出细碎的声响。"),
            ("h2", "一、海边的清晨"),
            ("p", "她说，看海要趁早。太阳一出来，海就变成了别人的风景；只有天将亮未亮的时候，海才是自己的。我听了很久，才明白她说的不是海，而是那种无人打扰的心境。"),
            ("quote", "潮水从不解释自己为什么来，又为什么走。它只是按照月亮的意思，认真地涨落。"),
            ("p", "岸边的芦苇已经抽穗，细细的穗子在风里摇，像无数支蘸饱了晨露的毛笔。偶尔有白鹭从滩涂上掠起，翅膀拍打水面，留下一圈一圈慢慢散开的涟漪。"),
            ("p", "等到太阳终于越过山脊，海面一下子亮了起来。所有的灰蓝都变成了碎金，连浪花也带着暖意。阿婆递给我一只刚出锅的饭团，说：趁热吃，凉了就硬了。"),
            ("p", "我忽然觉得，所谓好日子，大概就是这样：有人陪你等一场日出，也有一口热饭在手里。"),
        ]),
        ("山中一日", "Kx9vQ2LrT1s", [
            ("p", "上山的路并不陡，只是一直向上，像一句说得很慢的话。石阶缝里长着蕨草和不知名的小黄花，露水还没干，走几步，裤脚就湿了一片。"),
            ("p", "半山腰有一座废弃的凉亭，柱子上的红漆剥落了大半，露出底下灰白的木头。亭子里坐着一位背竹篓的老人，正在把刚采的草药一株株理齐。他抬头看我，笑着说：歇一歇吧，山又不会跑。"),
            ("img", "scene"),
            ("p", "我依言坐下。山里的静，不是没有声音的静：松针落地有声音，溪水绕过石头有声音，连远处啄木鸟敲树干的笃笃声，也一声一声地落进耳朵里。"),
            ("p", "老人说，他在这座山里走了四十年，认得每一条岔路，也认得每一种草药的脾气。有人问他为什么不搬到城里去，他指了指脚下的土：我的根在这里，挪了地方，就活不成了。"),
            ("p", "下山的时候，夕阳把我们的影子拉得很长。我回头看了一眼那座凉亭，它安安静静地立在暮色里，像一位不说再见的老朋友。"),
        ]),
        ("河边的灯火", "Rn4dB8pWs6a", [
            ("p", "小镇的河不宽，两岸却种满了垂柳。入夜以后，家家户户的灯亮起来，倒映在水里，被晚风揉成一河细碎的光。"),
            ("p", "河边有一家旧书店，门脸很小，木招牌上的字已经有些褪色。店主是个戴圆框眼镜的中年人，总坐在靠窗的位置修书。糨糊、棉线、小锤子摆了一桌，一本散了架的旧书在他手里，慢慢又有了筋骨。"),
            ("p", "我问他，如今买书的人少了，修书还有什么用。他低着头，把一根线穿过书脊，说：书和人一样，不能因为旧了，就随手丢掉。"),
            ("quote", "一页纸很轻，可它记着一个人的半生。你把它重新装订好，它就还能替那个人，再讲几年故事。"),
            ("p", "那天夜里，我在店里翻到一本旧诗集。扉页上有一行褪色的钢笔字：赠予阿宁，愿你永远对世界好奇。落款的年份，比我出生的日子还要早许多年。"),
            ("p", "我没有买下它，只是把它放回原处。走出书店时，河面上正好漂过一盏莲花灯，晃晃悠悠地，向着下游去了。"),
        ]),
        ("冬日晒场", "Zt2mF5cHn8u", [
            ("p", "冬天的村子，最热闹的地方是晒场。萝卜切成条，白菜码成垛，红薯干铺在竹匾里，一片一片，像把整个秋天的阳光都摊开来晒。"),
            ("p", "孩子们在草垛之间捉迷藏，笑声惊起一群麻雀。灶房里飘出蒸年糕的甜香，白茫茫的水汽顺着屋檐往上爬，一会儿就散了。"),
            ("p", "祖母坐在小竹椅上择菜，动作很慢，却一刻也不停。她说，过日子就像晒东西，急不得，也懒不得；太阳好的时候要赶紧翻一翻，阴天了就收起来，等下一个晴天。"),
            ("p", "傍晚起风了。大人们吆喝着收菜干，竹匾碰撞的声音在巷子里此起彼伏。我抱着一摞竹匾往屋里跑，忽然觉得，所谓年味，大概就是这些忙忙碌碌的、热腾腾的声响。"),
            ("p", "夜里下起了小雪。祖母把火盆拨旺，丢进几颗带壳的花生。火光明灭之间，她哼起一支很老的歌，歌词我已经记不清了，只记得那调子很慢，像雪落下来的样子。"),
        ]),
    ],
}

CHANGYE = {
    "title": "长夜将明",
    "author": "沈知白",
    "desc": "一座海边小城，三个普通人的夜晚与天亮。",
    "chapters": [
        ("第一章 夜班车", [
            "末班车在十一点十分驶出站台。车厢里只有四个人：司机老周，抱着一束栀子花的女孩，打瞌睡的中学生，还有坐在最后一排的我。",
            "老周开这条线已经十一年了。他说，夜里坐车的人各有各的心事，有人是刚下班，有人是睡不着，还有人，是舍不得回家。",
            "女孩在市中心上了一天班，花是买给母亲的。母亲住院以后，总念叨着病房里没有一点香味。她说这话时，把花抱得很紧，生怕夜风从车窗缝里钻进来，吹蔫了花瓣。",
            "车过跨海大桥的时候，海面黑沉沉的，只有远处的灯塔每隔几秒亮一下。老周说，那灯亮了快一百年，你说它是为了照给谁看呢？也许只是告诉夜里行船的人：别急，岸就在前面。",
            "中学生在终点站前醒来，揉着眼睛下车，书包带子拖在身后。老周冲他喊：慢点跑，明天还要上课呢。少年回头挥了挥手，很快消失在巷子的暗处。",
        ]),
        ("第二章 便利店的光", [
            "林夏在便利店上夜班，从晚上十点到早上七点。她说，自己见过这座小城最安静的样子，也见过它最狼狈的样子。",
            "凌晨两点，常有代驾司机进来买一杯最便宜的咖啡，坐在靠窗的位置缓一缓神。凌晨四点，环卫阿姨会来热一份便当，走的时候顺手把门口的纸箱收走。",
            "有个穿西装的男人，连续一周都在同一个时间来，只买一瓶矿泉水，站在门外喝很久。第八天，他终于开口，问林夏有没有热牛奶。林夏给他热了一杯，没收钱。",
            "男人捧着杯子，说公司倒了，房贷还不上，他不知道明天怎么跟家里开口。林夏听完，只是把柜台上的一小盆绿萝往他那边推了推，说：你看，它前阵子叶子全黄了，我以为活不成了，浇了几天水，又冒新芽了。",
            "后来男人再没来过。林夏偶尔会想起他，却并不担心。有些人在夜里停一停，只是为了天亮以后，能继续往前走。",
        ]),
        ("第三章 天台上的灯", [
            "阿哲在天台搭了一个小小的木棚，里面堆满捡来的旧零件：收音机、电风扇、坏掉的路灯头。他说，每一件坏掉的东西，都只是暂时睡着了。",
            "他把修好的第一盏灯，送给楼下独居的陈奶奶。陈奶奶的阳台正对着海，夜里黑漆漆的，晾衣服常常看不太清。灯装上那晚，陈奶奶煮了一锅糖水端上来，甜得阿哲直咧嘴。",
            "入秋以后，台风过境，整条街停电。阿哲把攒下的蓄电池和灯泡搬出来，在巷口挂起一串暖黄色的灯。邻居们搬着小板凳出来，在灯下分吃月饼，孩子们追着萤火虫跑。",
            "有人问他，修这些东西能赚几个钱。阿哲拧着螺丝，头也不抬地说：不赚钱，可灯亮起来的时候，楼下的人抬头看一眼，心里就踏实一点。这还不够值钱吗？",
            "等电来了，巷口的灯串也没拆。大家好像已经习惯了，晚饭后在那片暖黄的光里站一会儿，说几句闲话，再各自回家。",
        ]),
        ("第四章 信", [
            "母亲出院那天，女孩把一束新的栀子花放在副驾驶上。花是早上在街角买的，露水还挂在花瓣边缘。",
            "车经过跨海大桥时，正赶上日出。海面从深蓝慢慢变成灰白，又染上一层薄薄的金色。母亲摇下车窗，眯着眼睛看了很久，说：原来早上的海是这个颜色。",
            "她把脸转向女儿，忽然说：这些天辛苦你了。女孩握着方向盘，鼻子一酸，半天才应了一声。很多话她们都没有说出口，但好像也不需要再说了。",
            "同一时间，老周的车正驶回始发站。他关掉车灯，摘下帽子，在晨光里长长地舒了一口气。远处，第一班早班车已经亮起了灯牌。",
            "长夜总会过去。没有哪一种黑夜，能拦得住天亮。",
        ]),
    ],
}

XINGGUANG = [
    ("第一章 寄给春天的信", [
        "见字如面。窗外的玉兰开了，先是枝头冒出毛茸茸的花苞，不过两三场雨，就一朵接一朵地白了。我总在清晨经过那棵树，闻到一点清苦的香，便觉得这一天值得好好过。",
        "前些日子整理旧物，翻出你从前寄来的明信片。背面只有一句话：春天不是等来的，是一天一天走出来的。那时我并不懂，如今却慢慢明白了。",
        "愿你那里也有花开。如果还没有，就再耐心等一等。春天从来不会失约，它只是走得慢一些。",
    ]),
    ("第二章 寄给夏夜的信", [
        "夏夜的风是温热的，吹过阳台上的薄荷，带来一点凉意。楼下有人弹吉他，旋律断断续续，被蝉鸣盖了过去。",
        "我最近养成了一个习惯：睡前把当天遇见的三件小事写下来。可能是一杯刚好的咖啡，也可能是地铁上陌生人替我扶住的箱门。写下来以后才发现，原来平常的日子里，藏着这么多细小的善意。",
        "你不必事事都做得很好。累了就歇一歇，把没做完的事留到明天。夏天的夜晚那么长，足够做一个好梦。",
    ]),
    ("第三章 寄给秋天的信", [
        "秋天是从一场雨开始的。雨停以后，空气忽然清透了许多，梧桐叶落在人行道上，踩上去发出清脆的声响。",
        "我去了一趟郊外。稻田已经收割，只剩下一排排整齐的稻茬。农人在田埂上烧着枯叶，青烟袅袅地升起来，有股说不出的好闻的气味。",
        "你说你最近有些迷茫。其实秋天最懂得告别：叶子落了，不是树不要它，而是为了让树轻一点，熬过冬天。我们也可以偶尔放下一些东西，不必因此责怪自己。",
    ]),
    ("第四章 寄给冬天的信", [
        "下了今年冬天的第一场雪。雪不大，落在屋檐上，薄薄的一层，像撒了一把盐。孩子们在楼下欢呼，伸出舌头去接。",
        "屋里煮着一壶红茶，玻璃窗蒙上白雾。我在窗上画了一个笑脸，过一会儿，它又慢慢模糊了。",
        "一年又要过去了。回头看，好像没什么惊天动地的大事，可正是这些平平静静的日子，把我们一点点带到了这里。谢谢你还在读我的信。等雪化了，春天就不远了。",
    ]),
]

LIANGZI = {
    "title": "量子花园",
    "author": "顾行舟",
    "desc": "从一粒光子到一片森林，写给普通人的量子世界漫游记。",
    "chapters": [
        ("第一章 一粒光子的犹豫", [
            "想象你在花园里散步，看见一只蝴蝶停在花上。你确信它在那里，直到你走近，它忽然飞起来，变成了两三个模糊的影子。",
            "在微观世界里，粒子有时就是这样一种“犹豫”的存在。它并不是偷偷藏起来让我们找不到，而是在被观测之前，它真的没有确定的位置。物理学家把这种状态叫作“叠加”。",
            "这不是哲学家的文字游戏，而是实实在在的实验结果。让单个电子依次穿过两道狭缝，它竟然会同时留下两道痕迹，仿佛一颗石子能同时在水面画出两圈涟漪。",
            "更奇妙的是，一旦我们在狭缝旁装上“探测器”，想知道它究竟走了哪条路，那两圈涟漪就消失了。观测改变了结果。",
        ]),
        ("第二章 纠缠的两种花", [
            "花园的两端各有一盆花，一盆喜阳，一盆喜阴。假设有人把它们的种子装进同一个盒子，带到相隔千里的两个城市。打开盒子的瞬间，哪怕没人告诉另一座城市的人，他也能立刻知道自己手里是什么。",
            "量子的“纠缠”比这更彻底。两个粒子共同处于一种状态：单独看每一个，都像在随机犹豫；可一旦测量其中一个，另一个的状态也会同时确定。",
            "爱因斯坦曾把它称为“幽灵般的超距作用”，并怀疑背后藏着我们还没发现的规则。可后来的实验一个接一个地证明：世界在底层，确实比我们的直觉更自由。",
            "不必急着读懂所有公式。你只需要记住：我们以为彼此遥远，可有些联系，从一开始就写在了同一束波函数里。",
        ]),
        ("第三章 时间的方向", [
            "为什么打碎的杯子不会自己复原？为什么我们记得昨天，却不记得明天？热力学第二定律给出了一个朴素的方向：孤立系统的混乱程度，也就是“熵”，总是倾向于增加。",
            "宇宙从一场大火开始，一路向更均匀、更寒冷的方向走去。正是在这趟单向的旅程里，才偶尔出现了星系、海洋、花园，以及能够回望来路的我们。",
            "物理学家说，时间之箭不是基本方程里写好的，而是来自最初的极低熵状态。换句话说，我们之所以拥有“过去”和“未来”，是因为宇宙的开头，恰好足够特别。",
            "所以，当你在傍晚给花浇水，听见水渗进泥土的声音，不妨想一想：这一刻的秩序与温柔，是一百三十八亿年漫长时光里，偶然开出的花。",
        ]),
    ],
    "poem": ["我们由星尘构成，", "在无边的夜里，", "学习用一束微弱的光，", "辨认彼此的形状。"],
}

SHIJIAN = """---
title: 把时间还给生活
author: 周予安
---

# 一、我们为什么总是很忙

清晨七点，闹钟响第三遍才起床。通勤路上刷完三条短视频，午饭对着电脑解决，晚上回到家，明明累得不想动，却又舍不得睡，不知不觉熬到凌晨一点。

我们似乎陷入了一个怪圈：**事情永远做不完，休息永远不够用。** 可如果仔细回想，一天里真正重要的事，也许不过两三件。

> 忙碌并不总是勤奋的同义词。很多时候，它只是我们在逃避真正重要、却需要静下心来做的事。

造成这种状态的原因，通常有三个：

- 任务被无限切碎，注意力不断被打断
- 我们习惯用“完成更多”来证明自己的价值
- 很少为休息留出明确的时间，于是休息总带着愧疚

# 二、给日程留一点空白

时间管理的核心，不是把每一分钟都塞满，而是**为重要的事腾出空间**。一个可执行的方法，是每天只列三件“必须完成”的事。

| 优先级 | 事项 | 预计用时 |
| --- | --- | --- |
| P1 | 完成项目方案初稿 | 90 分钟 |
| P2 | 散步与拉伸 | 30 分钟 |
| P3 | 给家人打一个电话 | 15 分钟 |

具体可以从这几个小动作开始：

1. 早晨先做最难的那件事，不被消息通知打扰
2. 每工作五十分钟，站起来走一走，看看远处
3. 晚上留出半小时“无屏幕时间”，读几页书，或者只是发呆

```text
专注 50 分钟 → 休息 10 分钟
重复四次 → 给自己一段完整的空闲
```

# 三、把注意力交还给自己

有人问：慢下来，会不会被落下？恰恰相反。当我们不再被每一条消息牵着走，才有机会看清自己真正想去的地方。

- 吃饭的时候，专心吃饭
- 走路的时候，感受脚步和风
- 陪伴的时候，把手机扣在桌上

生活不是一份需要尽快提交的答卷。允许自己偶尔停下来，看一场落日，听一首老歌，给远方的朋友写一封长信。

> 愿你不被时间追赶，而是与时间并肩而行。

把时间还给生活，生活才会把滋味还给你。
"""

YUEYI = {
    "title": "纸上花园",
    "author": "许知微",
    "desc": "一本关于书、纸张与阅读的随笔小书。",
    "chapters": [
        ("第一章 纸的温度", [
            "纸是有记忆的。手指抚过书页，能摸到纤维的纹理，也能摸到时间留下的轻微起伏。一本被反复翻开的书，边角会起毛，书脊会松软，像一件被穿旧了的棉布衬衫。",
            "小时候最喜欢新书刚拆封的味道。油墨、胶水、纸浆混在一起，说不上香，却让人心里发亮。后来有了电子书，这种气味渐渐少了，可另一种东西留了下来：文字本身的光。",
            "无论载体怎样变化，阅读的本质没有变：一个孤独的人，在另一颗心灵那里，得到短暂而真诚的陪伴。",
        ]),
        ("第二章 书架上的时间", [
            "整理书架，其实就是整理自己走过的路。有些书买来多年没有拆封，说明当时的热情只是一阵风；有些书翻得卷了边，页脚写满潦草的批注，那一定是某个深夜，它恰好说中了你的心事。",
            "我不再强迫自己读完每一本书。读不下去，往往不是书不好，只是还没到相遇的时候。把书放回书架，等某个合适的下午，它自然会重新被你抽出来。",
            "书架不必壮观，只要每一本都和你有一点真实的联系，它就已经足够丰盛。",
        ]),
        ("第三章 把书读旧", [
            "古人说“读书破万卷”，我倒觉得，读“破”一本，比读“完”万卷更难。破，不是把书翻烂，而是把一本书真正读进生活里。",
            "你可以这样做：一边读，一边在页边写下此刻的疑问；读到喜欢的句子，抄在卡片上，夹进每天都会打开的本子里；读完以后，合上书，用自己的话讲给朋友听。",
            "当一本书开始改变你看待一棵树、一场雨、一个普通傍晚的方式，它就已经不再只是纸上的字，而成了你生命的一部分。",
            "愿你有几本读过很多遍的旧书，也愿你在每一次重读里，都能遇见一个比昨天更宽阔的自己。",
        ]),
    ],
}


# --------------------------------------------------------------------------------------
# Helpers
# --------------------------------------------------------------------------------------

def write(path: Path, text: str):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def xhtml(title: str, body: str) -> str:
    return f"""<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE html>
<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="zh-CN" lang="zh-CN">
<head>
  <meta charset="utf-8"/>
  <title>{xml_escape(title)}</title>
  <link rel="stylesheet" type="text/css" href="styles.css"/>
</head>
<body>
{body}
</body>
</html>
"""


def run_tool(tools: Path, args):
    env = dict(os.environ)
    env["QT_QPA_PLATFORM"] = "offscreen"
    for key in ("QT_EXTRA", "QT_ROOT", "QTDIR"):
        if env.get(key):
            env["PATH"] = str(Path(env[key]) / "bin") + os.pathsep + env.get("PATH", "")
    subprocess.run([str(tools)] + [str(a) for a in args], check=True, env=env)


def build_assets(tools: Path, assets: Path):
    assets.mkdir(parents=True, exist_ok=True)
    covers = [
        ("epub", "山海小记", "林砚", "EPUB", "sample-epub-3"),
        ("mobi", "长夜将明", "沈知白", "MOBI", "sample-mobi-10"),
        ("fb2", "量子花园", "顾行舟", "FB2", "sample-fb2-7"),
        ("docx", "纸上花园", "许知微", "DOCX", "sample-docx-0"),
        ("cbz", "纸上花园·夜与花", "墨阅画室", "CBZ", "sample-cbz-0"),
    ]
    for key, title, author, fmt, seed in covers:
        run_tool(tools, ["cover", assets / f"cover_{key}.jpg", title, author, fmt, seed])
    run_tool(tools, ["pdf", assets / "sample.pdf"])
    run_tool(tools, ["cbz", assets / "cbz_pages"])


# --------------------------------------------------------------------------------------
# EPUB
# --------------------------------------------------------------------------------------

def make_epub(assets: Path, out: Path):
    cover = assets / "cover_epub.jpg"
    scene = assets / "cbz_pages" / "page_2.png"
    tmp = assets / "epub_src"
    if tmp.exists():
        shutil.rmtree(tmp)
    write(tmp / "mimetype", "application/epub+zip")
    write(tmp / "META-INF/container.xml", """<?xml version="1.0" encoding="utf-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles>
    <rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>
  </rootfiles>
</container>
""")
    write(tmp / "OEBPS/styles.css", """
body { font-family: serif; line-height: 1.7; margin: 5%; }
h1 { font-size: 1.6em; margin: 1.2em 0 0.8em 0; text-align: center; }
h2 { font-size: 1.15em; margin: 1.2em 0 0.5em 0; color: #6b4f2a; }
p { text-indent: 2em; margin: 0.35em 0; }
p.center { text-indent: 0; text-align: center; }
p.author { text-indent: 0; text-align: right; font-style: italic; }
blockquote p { margin-left: 2em; margin-right: 1.5em; color: #6b5a44; font-style: italic; }
em { font-style: italic; }
strong { font-weight: bold; }
""")
    manifest = [
        '<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>',
        '<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>',
        '<item id="css" href="styles.css" media-type="text/css"/>',
        '<item id="cover-img" href="images/cover.jpg" media-type="image/jpeg" properties="cover-image"/>',
        '<item id="scene-img" href="images/scene.png" media-type="image/png"/>',
        '<item id="cover-page" href="cover.xhtml" media-type="application/xhtml+xml"/>',
    ]
    spine = ['<itemref idref="cover-page"/>']
    nav_points = []
    play = 1
    for i, (title, anchor, blocks) in enumerate(SHANHAI["chapters"], start=1):
        cid = f"chap{i}"
        manifest.append(f'<item id="{cid}" href="chapter{i}.xhtml" media-type="application/xhtml+xml"/>')
        spine.append(f'<itemref idref="{cid}"/>')
        body_parts = [f"<h1>{xml_escape(title)}</h1>"]
        for kind, val in blocks:
            if kind == "p":
                body_parts.append(f"<p>{xml_escape(val)}</p>")
            elif kind == "h2":
                body_parts.append(f'<h2 id="{anchor}">{xml_escape(val)}</h2>')
            elif kind == "quote":
                body_parts.append(f"<blockquote><p>{xml_escape(val)}</p></blockquote>")
            elif kind == "img":
                body_parts.append('<p class="center"><img src="images/scene.png" alt="山间小景"/></p>')
        write(tmp / f"OEBPS/chapter{i}.xhtml", xhtml(title, "\n".join(body_parts)))
        nav_points.append(f'''    <navPoint id="np{i}" playOrder="{play}">
      <navLabel><text>{xml_escape(title)}</text></navLabel>
      <content src="chapter{i}.xhtml"/>
      <navPoint id="np{i}-sub" playOrder="{play + 1}">
        <navLabel><text>{xml_escape(SHANHAI["chapters"][i-1][2][2][1])}</text></navLabel>
        <content src="chapter{i}.xhtml#{anchor}"/>
      </navPoint>
    </navPoint>''')
        play += 2

    write(tmp / "OEBPS/cover.xhtml", xhtml("封面", '<div class="cover"><p class="center"><img src="images/cover.jpg" alt="山海小记"/></p></div>'))
    write(tmp / "OEBPS/nav.xhtml", xhtml("目录", """<nav xmlns:epub="http://www.idpf.org/2007/ops" epub:type="toc" id="toc">
  <h1>目录</h1>
  <ol>
    <li><a href="chapter1.xhtml">潮声醒来之前</a>
      <ol><li><a href="chapter1.xhtml#hzYI7QmMKeY">一、海边的清晨</a></li></ol>
    </li>
    <li><a href="chapter2.xhtml">山中一日</a></li>
    <li><a href="chapter3.xhtml">河边的灯火</a></li>
    <li><a href="chapter4.xhtml">冬日晒场</a></li>
  </ol>
</nav>"""))
    write(tmp / "OEBPS/toc.ncx", f"""<?xml version="1.0" encoding="utf-8"?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">
  <head><meta name="dtb:uid" content="urn:moread:shanhai"/></head>
  <docTitle><text>山海小记</text></docTitle>
  <navMap>
{chr(10).join(nav_points)}
  </navMap>
</ncx>
""")
    write(tmp / "OEBPS/content.opf", f"""<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="bookid" xml:lang="zh-CN">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:identifier id="bookid">urn:moread:shanhai</dc:identifier>
    <dc:title>{xml_escape(SHANHAI["title"])}</dc:title>
    <dc:creator>{xml_escape(SHANHAI["author"])}</dc:creator>
    <dc:language>zh-CN</dc:language>
    <dc:publisher>墨阅文库</dc:publisher>
    <dc:description>{xml_escape(SHANHAI["desc"])}</dc:description>
    <meta property="dcterms:modified">2026-12-01T08:00:00Z</meta>
  </metadata>
  <manifest>
    {chr(10).join("    " + m for m in manifest)}
  </manifest>
  <spine toc="ncx">
    {chr(10).join("    " + s for s in spine)}
  </spine>
  <guide>
    <reference type="cover" title="封面" href="cover.xhtml"/>
    <reference type="toc" title="目录" href="nav.xhtml"/>
  </guide>
</package>
""")
    (tmp / "OEBPS/images").mkdir(exist_ok=True)
    shutil.copy(cover, tmp / "OEBPS/images/cover.jpg")
    shutil.copy(scene, tmp / "OEBPS/images/scene.png")

    if out.exists():
        out.unlink()
    with zipfile.ZipFile(out, "w") as zf:
        zf.write(tmp / "mimetype", "mimetype", compress_type=zipfile.ZIP_STORED)
        for path in sorted(tmp.rglob("*")):
            if path.is_file() and path.name != "mimetype":
                zf.write(path, path.relative_to(tmp).as_posix(), compress_type=zipfile.ZIP_DEFLATED)


# --------------------------------------------------------------------------------------
# FB2
# --------------------------------------------------------------------------------------

def make_fb2(assets: Path, out: Path):
    cover_b64 = base64.b64encode((assets / "cover_fb2.jpg").read_bytes()).decode("ascii")
    scene_b64 = base64.b64encode((assets / "cbz_pages" / "page_3.png").read_bytes()).decode("ascii")
    sections = []
    for i, (title, paras) in enumerate(LIANGZI["chapters"]):
        parts = [f'<section id="s{i+1}">', f"<title><p>{xml_escape(title)}</p></title>"]
        for j, p in enumerate(paras):
            # sprinkle italic/strong emphasis
            if j == 1 and i == 0:
                p_xml = xml_escape(p).replace("叠加", "<emphasis>叠加</emphasis>", 1)
            elif j == 0 and i == 1:
                p_xml = xml_escape(p).replace("纠缠", "<strong>纠缠</strong>", 1)
            else:
                p_xml = xml_escape(p)
            parts.append(f"<p>{p_xml}</p>")
            if i == 1 and j == 1:
                parts.append('<image l:href="#scene.png"/>')
        parts.append("</section>")
        sections.append("\n".join(parts))
    poem = """<poem><title><p>星尘短句</p></title>
      <stanza>
        <v>我们由星尘构成，</v>
        <v>在无边的夜里，</v>
        <v>学习用一束微弱的光，</v>
        <v>辨认彼此的形状。</v>
      </stanza>
    </poem>"""
    sections[-1] = sections[-1].replace("</section>", poem + "\n</section>")
    write(out, f"""<?xml version="1.0" encoding="utf-8"?>
<FictionBook xmlns="http://www.gribuser.ru/xml/fictionbook/2.0" xmlns:l="http://www.w3.org/1999/xlink">
  <description>
    <title-info>
      <genre>popular_science</genre>
      <author><first-name>行舟</first-name><last-name>顾</last-name></author>
      <book-title>{xml_escape(LIANGZI["title"])}</book-title>
      <annotation><p>{xml_escape(LIANGZI["desc"])}</p></annotation>
      <coverpage><image l:href="#cover.jpg"/></coverpage>
      <lang>zh-CN</lang>
    </title-info>
    <document-info><author><nickname>MoRead</nickname></author><date value="2026-12-01">2026-12-01</date></document-info>
  </description>
  <body>
    <title><p>{xml_escape(LIANGZI["title"])}</p></title>
    <epigraph><p>献给每一个仍愿意抬头看星星的人。</p></epigraph>
    {chr(10).join(sections)}
  </body>
  <binary id="cover.jpg" content-type="image/jpeg">{cover_b64}</binary>
  <binary id="scene.png" content-type="image/png">{scene_b64}</binary>
</FictionBook>
""")


# --------------------------------------------------------------------------------------
# DOCX
# --------------------------------------------------------------------------------------

def make_docx(assets: Path, out: Path):
    W = 'xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"'
    R = 'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"'
    content_types = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
  <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
  <Default Extension="xml" ContentType="application/xml"/>
  <Default Extension="jpeg" ContentType="image/jpeg"/>
  <Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>
  <Override PartName="/word/styles.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml"/>
  <Override PartName="/docProps/core.xml" ContentType="application/vnd.openxmlformats-package.core-properties+xml"/>
</Types>"""
    rels = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
  <Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/>
  <Relationship Id="rId2" Type="http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties" Target="docProps/core.xml"/>
</Relationships>"""
    doc_rels = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
  <Relationship Id="rIdImg1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/image" Target="media/image1.jpeg"/>
</Relationships>"""
    core = f"""<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<cp:coreProperties xmlns:cp="http://schemas.openxmlformats.org/package/2006/metadata/core-properties" xmlns:dc="http://purl.org/dc/elements/1.1/">
  <dc:title>{xml_escape(YUEYI["title"])}</dc:title>
  <dc:creator>{xml_escape(YUEYI["author"])}</dc:creator>
  <dc:description>{xml_escape(YUEYI["desc"])}</dc:description>
</cp:coreProperties>"""
    styles = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<w:styles xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">
  <w:style w:type="paragraph" w:styleId="Title"><w:name w:val="Title"/><w:pPr><w:jc w:val="center"/></w:pPr><w:rPr><w:b/><w:sz w:val="40"/></w:rPr></w:style>
  <w:style w:type="paragraph" w:styleId="Heading1"><w:name w:val="heading 1"/><w:pPr><w:outlineLvl w:val="0"/></w:pPr><w:rPr><w:b/></w:rPr></w:style>
  <w:style w:type="paragraph" w:styleId="Heading2"><w:name w:val="heading 2"/><w:pPr><w:outlineLvl w:val="1"/></w:pPr><w:rPr><w:b/></w:rPr></w:style>
  <w:style w:type="paragraph" w:styleId="Quote"><w:name w:val="Quote"/><w:pPr><w:ind w:left="560"/></w:pPr><w:rPr><w:i/></w:rPr></w:style>
</w:styles>"""

    def run(text, bold=False, italic=False, underline=False, color=None, br=False):
        rpr = "<w:rPr>"
        if bold: rpr += "<w:b/>"
        if italic: rpr += "<w:i/>"
        if underline: rpr += '<w:u w:val="single"/>'
        if color: rpr += f'<w:color w:val="{color}"/>'
        rpr += "</w:rPr>"
        if text is None:
            return f"<w:r>{rpr}<w:br/></w:r>"
        return f'<w:r>{rpr}<w:t xml:space="preserve">{xml_escape(text)}</w:t></w:r>'

    def p(runs, style=None, jc=None, numId=None, ilvl=0):
        ppr = ""
        if style: ppr += f'<w:pStyle w:val="{style}"/>'
        if numId is not None:
            ppr += f'<w:numPr><w:ilvl w:val="{ilvl}"/><w:numId w:val="{numId}"/></w:numPr>'
        if jc: ppr += f'<w:jc w:val="{jc}"/>'
        return f"<w:p>{'<w:pPr>'+ppr+'</w:pPr>' if ppr else ''}{runs}</w:p>"

    body = []
    body.append(p(run("纸上花园", bold=True), style="Title"))
    body.append(p(run("许知微 著", italic=True), jc="center"))
    body.append(p(run("—— 一本关于书、纸张与阅读的随笔小书 ——", color="8A5A2C"), jc="center"))
    # Ch1
    body.append(p(run("第一章 纸的温度", bold=True), style="Heading1"))
    lead = "纸是有记忆的。"
    phrase = "油墨、胶水、纸浆混在一起"
    for i, para in enumerate(YUEYI["chapters"][0][1]):
        if i == 0 and para.startswith(lead):
            body.append(p(run(lead, bold=True) + run(para[len(lead):])))
        elif phrase in para:
            head, tail = para.split(phrase, 1)
            body.append(p(run(head) + run(phrase, italic=True) + run(tail)))
        else:
            body.append(p(run(para)))
    body.append(p(run("“无论载体怎样变化，阅读的本质没有变。”", italic=True, color="6B5A44"), style="Quote"))
    # Ch2 with image, subheading, list, table
    body.append("<w:p><w:r><w:drawing><wp:inline xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"><wp:extent cx=\"3000000\" cy=\"4200000\"/><a:graphic><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><pic:pic xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><pic:blipFill><a:blip r:embed=\"rIdImg1\"/></pic:blipFill><pic:spPr/></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing></w:r></w:p>")
    body.append(p(run("第二章 书架上的时间", bold=True), style="Heading1"))
    body.append(p(run("整理书架，就是在整理自己", bold=True), style="Heading2"))
    for para in YUEYI["chapters"][1][1]:
        body.append(p(run(para)))
    body.append(p(run("我的三条整理原则：", bold=True)))
    for item in ["把书按“想读、在读、读过”分成三摞", "每年重读一本旧书，在扉页写下日期", "允许有些书只读一半，不必勉强"]:
        body.append(p(run(item), numId=1, ilvl=0))
    body.append(p(run("表 1  我的阅读时间分配", bold=True), jc="center"))
    rows = [("时段", "时长", "用途"), ("清晨", "30 分钟", "读诗与随笔"), ("午休", "15 分钟", "翻杂志"), ("睡前", "45 分钟", "读长篇")]
    tbl = '<w:tbl><w:tblPr><w:tblBorders><w:top w:val="single" w:sz="4" w:color="B8A88E"/><w:left w:val="single" w:sz="4" w:color="B8A88E"/><w:bottom w:val="single" w:sz="4" w:color="B8A88E"/><w:right w:val="single" w:sz="4" w:color="B8A88E"/><w:insideH w:val="single" w:sz="4" w:color="B8A88E"/><w:insideV w:val="single" w:sz="4" w:color="B8A88E"/></w:tblBorders></w:tblPr>'
    for ri, row in enumerate(rows):
        tbl += "<w:tr>"
        for cell in row:
            tbl += f'<w:tc><w:tcPr><w:tcW w:w="2800" w:type="dxa"/></w:tcPr><w:p>{run(cell, bold=(ri == 0))}</w:p></w:tc>'
        tbl += "</w:tr>"
    tbl += "</w:tbl>"
    body.append(tbl)
    # Ch3
    body.append(p(run("第三章 把书读旧", bold=True), style="Heading1"))
    for i, para in enumerate(YUEYI["chapters"][2][1]):
        if i == 3:
            body.append(p(run(para[:16], underline=True) + run(para[16:])))
        else:
            body.append(p(run(para)))

    document = f"""<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<w:document {W} {R}><w:body>{''.join(body)}<w:sectPr/></w:body></w:document>"""
    numbering = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<w:numbering xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main">
  <w:abstractNum w:abstractNumId="0"><w:lvl w:ilvl="0"><w:start w:val="1"/><w:numFmt w:val="bullet"/><w:lvlText w:val="•"/></w:lvl></w:abstractNum>
  <w:num w:numId="1"><w:abstractNumId w:val="0"/></w:num>
</w:numbering>"""
    if out.exists():
        out.unlink()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("[Content_Types].xml", content_types)
        zf.writestr("_rels/.rels", rels)
        zf.writestr("word/document.xml", document)
        zf.writestr("word/styles.xml", styles)
        zf.writestr("word/_rels/document.xml.rels", doc_rels)
        zf.writestr("word/numbering.xml", numbering)
        zf.writestr("docProps/core.xml", core)
        zf.write(assets / "cover_docx.jpg", "docProps/thumbnail.jpeg")
        zf.write(assets / "cbz_pages" / "page_1.png", "word/media/image1.jpeg")


# --------------------------------------------------------------------------------------
# TXT
# --------------------------------------------------------------------------------------

def make_txt(out: Path):
    lines = [f"书名：星光下的信", "作者：苏禾", ""]
    for title, paras in XINGGUANG:
        lines.append(title)
        lines.append("")
        for para in paras:
            lines.append(para)
            lines.append("")
    write(out, "\n".join(lines).rstrip() + "\n")


# --------------------------------------------------------------------------------------
# Markdown
# --------------------------------------------------------------------------------------

def make_md(out: Path):
    write(out, SHIJIAN)


# --------------------------------------------------------------------------------------
# MOBI (PalmDOC + MOBI 6)
# --------------------------------------------------------------------------------------

def palmdoc_compress(data: bytes) -> bytes:
    out = bytearray()
    i = 0
    n = len(data)
    while i < n:
        # Try LZ77 back-reference.
        best_len = 0
        best_dist = 0
        if i >= 1 and i + 3 <= n:
            window_start = max(0, i - 2047)
            # Limit search effort (data is small).
            for j in range(i - 1, window_start - 1, -1):
                l = 0
                while l < 10 and i + l < n and data[j + l] == data[i + l]:
                    l += 1
                if l >= 3 and l > best_len:
                    best_len = l
                    best_dist = i - j
                    if l == 10:
                        break
        if best_len >= 3:
            pair = ((best_dist << 3) | (best_len - 3)) & 0x3FFF
            out += struct.pack(">H", 0x8000 | pair)
            i += best_len
            continue
        c = data[i]
        if c == 0x20 and i + 1 < n and 0x40 <= data[i + 1] <= 0x7F:
            out += bytes([data[i + 1] ^ 0x80])
            i += 2
        elif c == 0 or 0x09 <= c <= 0x7F:
            if c == 0x20:
                pass
            out.append(c)
            i += 1
        else:
            # Literal run.
            j = i
            while j < n and j - i < 8:
                cj = data[j]
                if cj == 0 or 0x09 <= cj <= 0x7F:
                    break
                j += 1
            if j == i:
                out.append(c)
                i += 1
            else:
                out.append(j - i)
                out += data[i:j]
                i = j
    return bytes(out)


def make_mobi(assets: Path, out: Path):
    cover = (assets / "cover_mobi.jpg").read_bytes()
    parts = ['<html><head><title>长夜将明</title><guide></guide></head><body>']
    for ci, (title, paras) in enumerate(CHANGYE["chapters"]):
        if ci > 0:
            parts.append('<mbp:pagebreak/>')
        parts.append(f'<h1>{html.escape(title)}</h1>')
        if ci == 0:
            parts.append('<p><img recindex="00001"/></p>')
        for para in paras:
            parts.append(f'<p>{html.escape(para)}</p>')
    parts.append("</body></html>")
    text = "".join(parts).encode("utf-8")
    text_len = len(text)

    chunks = [text[i:i + 4096] for i in range(0, len(text), 4096)]
    rec_count = len(chunks)
    text_records = [palmdoc_compress(c) for c in chunks]
    first_image_index = 1 + rec_count

    title_bytes = "长夜将明".encode("utf-8")
    exth_records = []
    def exth_rec(tag, payload):
        return struct.pack(">II", tag, len(payload) + 8) + payload
    exth_records.append(exth_rec(100, "沈知白".encode("utf-8")))
    exth_records.append(exth_rec(101, "墨阅文库".encode("utf-8")))
    exth_records.append(exth_rec(103, CHANGYE["desc"].encode("utf-8")))
    exth_records.append(exth_rec(201, struct.pack(">I", 0)))
    exth_records.append(exth_rec(503, title_bytes))
    exth_body = b"".join(exth_records)
    exth_total = 12 + len(exth_body)
    pad = (4 - exth_total % 4) % 4
    exth = b"EXTH" + struct.pack(">II", exth_total, len(exth_records)) + exth_body + b"\x00" * pad

    mobi_header_len = 232
    title_offset = 16 + mobi_header_len + len(exth)
    rec0 = bytearray(title_offset + len(title_bytes) + 8)
    struct.pack_into(">H", rec0, 0, 2)              # PalmDOC compression
    struct.pack_into(">I", rec0, 4, text_len)
    struct.pack_into(">H", rec0, 8, rec_count)
    struct.pack_into(">H", rec0, 10, 4096)
    struct.pack_into(">H", rec0, 12, 0)             # no encryption
    rec0[16:20] = b"MOBI"
    struct.pack_into(">I", rec0, 20, mobi_header_len)
    struct.pack_into(">I", rec0, 24, 2)             # Mobipocket book
    struct.pack_into(">I", rec0, 28, 65001)         # UTF-8
    struct.pack_into(">I", rec0, 32, 0x4D4F5245)    # unique id
    struct.pack_into(">I", rec0, 36, 6)             # MOBI 6
    for off in (40, 44, 48, 52, 56, 60, 64, 68, 72, 76):
        struct.pack_into(">I", rec0, off, 0xFFFFFFFF)
    struct.pack_into(">I", rec0, 80, first_image_index)  # first non-text
    struct.pack_into(">I", rec0, 84, title_offset)
    struct.pack_into(">I", rec0, 88, len(title_bytes))
    struct.pack_into(">I", rec0, 92, 0)             # locale
    struct.pack_into(">I", rec0, 108, first_image_index)
    struct.pack_into(">I", rec0, 128, 0x40)         # EXTH present
    struct.pack_into(">I", rec0, 164, 0xFFFFFFFF)   # DRM offset
    struct.pack_into(">I", rec0, 168, 0)            # DRM count
    struct.pack_into(">I", rec0, 180, 0)            # DRM size
    struct.pack_into(">I", rec0, 184, 0)            # DRM flags
    struct.pack_into(">H", rec0, 240, 0)            # fill
    struct.pack_into(">H", rec0, 242, 0)            # trailing data flags
    struct.pack_into(">I", rec0, 244, 0xFFFFFFFF)   # NCX index
    rec0[16 + mobi_header_len:16 + mobi_header_len + len(exth)] = exth
    rec0[title_offset:title_offset + len(title_bytes)] = title_bytes

    records = [bytes(rec0)] + text_records + [cover]
    num_records = len(records)
    header = bytearray(78)
    pdb_name = "长夜将明".encode("utf-8")[:31]
    header[0:len(pdb_name)] = pdb_name
    struct.pack_into(">H", header, 32, 0)    # attributes
    struct.pack_into(">H", header, 34, 0)    # version
    struct.pack_into(">I", header, 36, 0x7A000001)
    struct.pack_into(">I", header, 40, 0x7A000001)
    struct.pack_into(">I", header, 44, 0)
    struct.pack_into(">I", header, 48, 0)
    struct.pack_into(">I", header, 52, 0)
    struct.pack_into(">I", header, 56, 0)
    header[60:64] = b"BOOK"
    header[64:68] = b"MOBI"
    struct.pack_into(">I", header, 68, num_records + 1)
    struct.pack_into(">I", header, 72, 0)
    struct.pack_into(">H", header, 76, num_records)

    offset = 78 + 8 * num_records + 2
    rec_info = bytearray()
    for i, rec in enumerate(records):
        rec_info += struct.pack(">IB3s", offset, 0, bytes([0, 0, i & 0xFF]))
        offset += len(rec)
    with open(out, "wb") as f:
        f.write(header)
        f.write(rec_info)
        f.write(b"\x00\x00")
        for rec in records:
            f.write(rec)


# --------------------------------------------------------------------------------------
# CBZ
# --------------------------------------------------------------------------------------

def make_cbz(assets: Path, out: Path):
    if out.exists():
        out.unlink()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("ComicInfo.xml", f"""<?xml version="1.0" encoding="utf-8"?>
<ComicInfo><Title>纸上花园·夜与花</Title><Writer>墨阅画室</Writer><Summary>四页关于花园、风与月亮的短篇画集。</Summary></ComicInfo>""")
        for i in range(1, 5):
            zf.write(assets / "cbz_pages" / f"page_{i}.png", f"pages/page_{i:02d}.png")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tools", default="")
    ap.add_argument("--assets", default="")
    ap.add_argument("--out", default=str(ROOT / "samples"))
    ap.add_argument("--reuse-assets", action="store_true")
    args = ap.parse_args()
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    assets = Path(args.assets) if args.assets else Path(tempfile.gettempdir()) / "moread_sample_assets"
    tools = Path(args.tools) if args.tools else ROOT / "build" / "moread_sample_tools.exe"
    if not (args.reuse_assets and (assets / "sample.pdf").exists()):
        build_assets(tools, assets)

    shutil.copy(assets / "sample.pdf", out_dir / "06_阅读的艺术.pdf")
    make_epub(assets, out_dir / "01_山海小记.epub")
    make_mobi(assets, out_dir / "02_长夜将明.mobi")
    make_txt(out_dir / "03_星光下的信.txt")
    make_fb2(assets, out_dir / "04_量子花园.fb2")
    make_md(out_dir / "05_把时间还给生活.md")
    make_docx(assets, out_dir / "07_纸上花园.docx")
    make_cbz(assets, out_dir / "08_纸上花园·夜与花.cbz")
    print("Samples generated in", out_dir)
    for p in sorted(out_dir.iterdir()):
        print(" -", p.name, p.stat().st_size, "bytes")


if __name__ == "__main__":
    main()