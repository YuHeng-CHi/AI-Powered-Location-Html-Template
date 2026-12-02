# 「在学习的鱼」审核站 · 云服务器部署包

这个目录就是可以直接上传到服务器的**纯静态站点**，不需要装任何运行时。

## 当前实际情况（先看这个）

查下来域名现在仍然解析到 **124.223.208.123**（腾讯云，Ubuntu + nginx 1.24.0），
那台机器目前访问 `/` 和 `/space/` 都返回 **404**。
也就是说：**如果审核方按域名访问，看到的是 nginx 的 404 页，不是个人空间。**

本机（Windows）上跑的那个 80 端口服务，只对局域网/本机可见，跟这个域名没有关系。

## 上传步骤

```bash
# 1. 本机打包了这个目录后，用 scp 传到服务器（换成你的账号和路径）
scp -r space-site/* root@124.223.208.123:/var/www/zaixuexidexiaoq.cn/

# 2. 服务器上放 nginx 配置
sudo cp nginx-zaixuexidexiaoq.cn.conf /etc/nginx/sites-available/zaixuexidexiaoq.cn
sudo ln -sf /etc/nginx/sites-available/zaixuexidexiaoq.cn /etc/nginx/sites-enabled/

# 3. 检查并重载
sudo nginx -t && sudo systemctl reload nginx
```

## 验证

```bash
curl -I http://zaixuexidexiaoq.cn/            # 期望 200
curl -s http://zaixuexidexiaoq.cn/ | head -20 # 应看到「在学习的鱼」
```

## 目录内容

```
space-site/
  index.html                       个人空间首页（无 JS、无外部依赖）
  style.css                        样式
  img/hero-autumn.webp             秋日林荫道
  img/photo-building.webp          教学楼
  img/photo-eaves.webp             屋檐
  nginx-zaixuexidexiaoq.cn.conf    nginx 站点配置
```

整站约 **256 KB**，首屏在 Fast 3G 下约 1.6 秒。

## 页面上还要改一处

备案号下来后，编辑 `index.html` 页脚，把注释的那行取消注释并填上号码：

```html
<!-- <span>黑ICP备00000000号</span> -->
```
