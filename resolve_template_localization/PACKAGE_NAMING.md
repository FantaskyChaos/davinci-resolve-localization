# 中文化模板包发行命名规范

项目固定只有两个发行版本，不再按功能拆分多个定制包。

## 纯汉化版

只包含语言和显示层修改，例如模板名称、分类名称、Inspector 属性、说明文字和默认文字。

```text
Templates汉化版_21.1.1.drfx
```

## 定制版

只有一个定制发行通道。在对应纯汉化版基础上，包含用户需求驱动的全部修改，例如音效、默认参数、资源和行为增强。

```text
Templates汉化版_21.1.1_定制版.drfx
```

## 继承关系

```text
官方原始 Templates.drfx
        ↓
Templates汉化版_21.1.1.drfx
        ↓
Templates汉化版_21.1.1_定制版.drfx
```

定制版不能反向覆盖纯汉化版。两者使用同一个 Resolve 版本号，但分别记录 `edition`：

```json
{
  "resolveVersion": "21.1.1",
  "edition": "localized",
  "packageName": "Templates汉化版_21.1.1.drfx"
}
```

定制版仅将 `edition` 改为 `custom`，包名改为带 `_定制版` 的形式。Resolve 新版本发布时，两种包同步升级，例如：

```text
Templates汉化版_21.2.0.drfx
Templates汉化版_21.2.0_定制版.drfx
```
