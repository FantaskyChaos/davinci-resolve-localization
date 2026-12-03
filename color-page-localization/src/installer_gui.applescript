-- DaVinci Resolve Color Page Localization Installer GUI (macOS 11.0+ Universal)
property appVersion : "1.0.2"

on run argv
	if (count of argv) >= 1 then
		set resPath to (item 1 of argv) as text
		if resPath does not end with "/" then set resPath to resPath & "/"
	else
		set mePath to POSIX path of (path to me)
		if mePath ends with ".app/" then
			set resPath to mePath & "Contents/Resources/"
		else if mePath ends with ".app" then
			set resPath to mePath & "/Contents/Resources/"
		else
			set resPath to (do shell script "dirname \"$(dirname " & quoted form of mePath & ")\"") & "/"
		end if
	end if

	set pyScript to resPath & "scripts/install_color_cn.py"
	set installCmd to resPath & "安装调色页面汉化.command"
	set rollbackCmd to resPath & "卸载回滚调色汉化.command"

	if (count of argv) >= 2 and ((item 2 of argv) as text) is "--selftest-paths" then
		do shell script "test -f " & quoted form of pyScript & " && test -x " & quoted form of installCmd & " && test -x " & quoted form of rollbackCmd
		return pyScript
	end if

	-- 0. Locate working python3 (Xcode CLT / Apple stub / Homebrew / python.org)
	try
		set pyBin to do shell script "for c in /usr/bin/python3 /Library/Frameworks/Python.framework/Versions/Current/bin/python3 /opt/homebrew/bin/python3 /usr/local/bin/python3; do if [ -x \"$c\" ] && \"$c\" -c 'import sys' >/dev/null 2>&1; then echo \"$c\"; exit 0; fi; done; exit 1"
	on error
		display alert "未检测到 Python 3" message "此安装器需要系统的 Python 3 环境。请在弹窗中安装 Apple 命令行开发者工具，或直接双击包内的「安装调色页面汉化.command」在终端运行。" as critical buttons {"打开终端执行", "好"} default button "打开终端执行"
		if button returned of result is "打开终端执行" then
			tell application "Terminal"
				activate
				do script "bash " & quoted form of installCmd
			end tell
		end if
		return
	end try

	-- 1. Run preflight inspect (no root required)
	try
		set inspectJson to do shell script quoted form of pyBin & " -B " & quoted form of pyScript & " inspect"
	on error errMsg
		display alert "预检失败" message errMsg as critical buttons {"好"} default button "好"
		return
	end try

	set summaryText to do shell script quoted form of pyBin & " -B -c " & quoted form of ("import json,sys; d=json.loads(sys.stdin.read()); " & ¬
		"ver=d.get('version','未知'); " & ¬
		"arches='/'.join(d.get('davui_arches',[])) or '未知'; " & ¬
		"inst='已安装' if d.get('already_loaded') else '未安装'; " & ¬
		"co=d.get('coexistence',{}); " & ¬
		"fl='已共存' if co.get('fairlight_cn_present') else '未安装'; " & ¬
		"fu='已共存' if co.get('fusion_zh_drfx_present') else '未安装'; " & ¬
		"rs='\\n'.join(d.get('reasons',[])); " & ¬
		"print(f'Resolve 版本：{ver}（{arches}）\\n调色汉化状态：{inst}\\nFairlight 汉化：{fl} | Fusion 汉化：{fu}' + (f'\\n\\n提示：{rs}' if rs else ''))") & " <<< " & quoted form of inspectJson

	set userChoice to button returned of (display dialog "DaVinci Resolve 调色页面官方汉化恢复补丁 v" & appVersion & return & return & summaryText & return & return & "请选择操作（操作前请先退出 DaVinci Resolve；确认后会提示输入本机管理员密码）：" buttons {"取消", "卸载 / 回滚", "安装调色汉化"} default button "安装调色汉化" with title "DaVinci Resolve 调色汉化安装器 v" & appVersion)

	if userChoice is "取消" then
		return
	else if userChoice is "安装调色汉化" then
		try
			set outJson to do shell script quoted form of pyBin & " -B " & quoted form of pyScript & " install --apply" with administrator privileges
			set msg to do shell script quoted form of pyBin & " -B -c " & quoted form of ("import json,sys; d=json.loads(sys.stdin.read()); " & ¬
				"print('安装成功！\\nResolve 版本：' + str(d.get('version','')) + '（' + '/'.join(d.get('arches',[])) + '）\\n备份位置：' + d.get('backup','') + '\\n签名校验：' + str(d.get('signature_verified'))) if d.get('state') in ('installed','updated') else print('未执行安装：\\n' + '\\n'.join(d.get('reasons',['未知原因'])))") & " <<< " & quoted form of outJson
			display dialog msg buttons {"完成"} default button "完成" with title "安装结果 v" & appVersion
		on error errMsg number errNum
			if errNum is -128 then return
			if errMsg contains "Operation not permitted" or errMsg contains "Permission denied" then
				set fbChoice to button returned of (display alert "需要改用终端权限安装" message "当前 macOS 限制了图形安装器直接修改「应用程序」目录（App 管理隐私限制）。点击下方按钮可直接调起「终端」完成安装，只需输入开机密码即可。" & return & return & "详细报错：" & errMsg as warning buttons {"取消", "在终端中安装"} default button "在终端中安装")
				if fbChoice is "在终端中安装" then
					tell application "Terminal"
						activate
						do script "bash " & quoted form of installCmd
					end tell
				end if
			else
				display alert "安装出错" message errMsg as critical buttons {"在终端中重试", "好"} default button "好"
				if button returned of result is "在终端中重试" then
					tell application "Terminal"
						activate
						do script "bash " & quoted form of installCmd
					end tell
				end if
			end if
		end try
	else if userChoice is "卸载 / 回滚" then
		try
			set outJson to do shell script quoted form of pyBin & " -B " & quoted form of pyScript & " rollback --apply" with administrator privileges
			set msg to do shell script quoted form of pyBin & " -B -c " & quoted form of ("import json,sys; d=json.loads(sys.stdin.read()); " & ¬
				"print('已成功还原至官方原版！') if d.get('state')=='rolled_back' else print('无法回滚：\\n' + '\\n'.join(d.get('reasons',['未知原因'])))") & " <<< " & quoted form of outJson
			display dialog msg buttons {"完成"} default button "完成" with title "回滚结果 v" & appVersion
		on error errMsg number errNum
			if errNum is -128 then return
			if errMsg contains "Operation not permitted" or errMsg contains "Permission denied" then
				set fbChoice to button returned of (display alert "需要改用终端权限还原" message "当前 macOS 限制了图形安装器直接修改「应用程序」目录。点击下方按钮可直接调起「终端」完成还原。" as warning buttons {"取消", "在终端中还原"} default button "在终端中还原")
				if fbChoice is "在终端中还原" then
					tell application "Terminal"
						activate
						do script "bash " & quoted form of rollbackCmd
					end tell
				end if
			else
				display alert "回滚出错" message errMsg as critical buttons {"好"} default button "好"
			end if
		end try
	end if
end run
