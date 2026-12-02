        // ============== 日常活动功能 ==============
        window.isDailyTaskRunning = false;
        window.isTaskZoneRunning = false;
        const ACTIVITY_REPORT_TIMEOUT_MS = 60000;
        let dailyActivityBatch = null;
        // 原生回执没有请求 ID；旧回执未返回时不能发同名的新请求。
        const unresolvedActivityReports = new Set();

        window.updateDailyTaskStatus = function(text, isRunning) {
            const report = !isRunning && typeof text === 'string' && text.match(/^([^：]+)：已发 \d+ 包，失败 \d+ 包/);
            if (report && unresolvedActivityReports.delete(report[1])) return;
            if (dailyActivityBatch) {
                const batch = dailyActivityBatch;
                if (report && report[1] === batch.steps[batch.index].reportLabel) {
                    clearTimeout(batch.timer);
                    batch.reports.push(text);
                    batch.index++;
                    dispatchDailyActivityStep(batch);
                }
                return; // 其他模块的回调不能解锁当前活动批次。
            }
            renderDailyTaskStatus(text, isRunning);
        };

        function renderDailyTaskStatus(text, isRunning) {
            var statusEl = document.getElementById('daily-task-status');
            if (statusEl) {
                statusEl.textContent = text;
                statusEl.style.color = isRunning ? 'var(--color-primary)' : 'var(--color-text-secondary)';
            }
            window.isDailyTaskRunning = isRunning;

            // 更新所有相关按钮状态
            var dailyBtn = document.getElementById('complete-daily-tasks');
            var trialBtn = document.getElementById('complete-trial-tasks');
            var danceBtn = document.getElementById('complete-dance-tasks');

            if (dailyBtn) {
                dailyBtn.disabled = isRunning;
                dailyBtn.textContent = isRunning ? '执行中...' : '一键完成';
            }
            if (trialBtn) {
                trialBtn.disabled = isRunning;
                trialBtn.textContent = isRunning ? '执行中...' : '一键试炼';
            }
            if (danceBtn) {
                danceBtn.disabled = isRunning;
                danceBtn.textContent = isRunning ? '执行中...' : '一键跳舞';
            }
            var activityBtn = document.getElementById('complete-activity-tasks');
            if (activityBtn) {
                activityBtn.disabled = isRunning;
                activityBtn.textContent = isRunning ? '执行中...' : '一键活动';
            }
        }

        // 一键完成日常活动
        window.completeDailyTasks = function() {
            if (window.isDailyTaskRunning) return;

            // 收集选中的任务（新增活动）- 只处理每日模块
            var flags = 0;
            if (document.getElementById('daily-deep-dig').checked) flags |= 0x01;   // 深度挖宝
            if (document.getElementById('daily-card').checked) flags |= 0x02;       // 每日卡牌
            if (document.getElementById('daily-gift').checked) flags |= 0x04;       // 每日礼包
            if (document.getElementById('weekly-gift').checked) flags |= 0x08;      // 每周礼包
            if (document.getElementById('family-checkin').checked) flags |= 0x10;   // 家族考勤
            if (document.getElementById('family-report').checked) flags |= 0x20;    // 家族报道
            if (document.getElementById('family-defend').checked) flags |= 0x40;    // 家族保卫
            if (document.getElementById('shop-surprise').checked) flags |= 0x80;    // 商城惊喜

            if (flags === 0) {
                window.updateDailyTaskStatus('请至少勾选一项日常活动', false);
                window.updateHelperText('请至少勾选一项日常活动');
                return;
            }

            window.updateDailyTaskStatus('正在执行日常活动，请勿操作...', true);
            window.updateHelperText('正在执行日常活动，请勿操作...');

            // 发送到C++端
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({
                    type: 'daily_tasks',
                    flags: flags
                });
            }
        };

        // 按实际发包回执串行下发；这些回执不能证明服务端结算成功。
        function dispatchDailyActivityStep(batch) {
            if (dailyActivityBatch !== batch) return;
            const step = batch.steps[batch.index];
            if (!step) {
                dailyActivityBatch = null;
                renderDailyTaskStatus('已收到 ' + batch.reports.length + ' 项发包回执；结算结果未确认', false);
                window.updateHelperText(batch.reports.join('；') + '。结算结果未确认。');
                return;
            }
            renderDailyTaskStatus('等待 ' + step.label + ' 发包回执（' + (batch.index + 1) + '/' + batch.steps.length + '）…', true);
            try {
                window.chrome.webview.postMessage(step.msg);
            } catch (error) {
                dailyActivityBatch = null;
                renderDailyTaskStatus(step.label + ' 请求未能提交，批次已停止', false);
                return;
            }
            batch.timer = setTimeout(function() {
                if (dailyActivityBatch !== batch) return;
                unresolvedActivityReports.add(step.reportLabel);
                dailyActivityBatch = null;
                renderDailyTaskStatus(step.label + ' 未返回发包回执，未下发剩余活动；请查看日志', false);
            }, ACTIVITY_REPORT_TIMEOUT_MS);
        }

        window.completeActivityTasks = function() {
            if (window.isDailyTaskRunning) return;
            const options = [
                { id: 'act-run-competition', label: '障碍赛跑', reportLabel: '障碍赛跑', msg: { type: 'daily_run_competition', times: 3 } },
                { id: 'act-jinpingfu-wish', label: '金平府祈愿', reportLabel: '金平府祈愿', msg: { type: 'daily_jinpingfu_wish', times: 3, hold_ms: 300 } },
                { id: 'act-knowledge-garden', label: '知识小天地', reportLabel: '知识小天地', msg: { type: 'daily_knowledge_garden', times: 1, hold_ms: 300 } },
                { id: 'act-gomoku', label: '五子棋', reportLabel: '场景活动', msg: { type: 'daily_gomoku', times: 1 } }
            ];
            const steps = options.filter(step => document.getElementById(step.id).checked);
            if (!steps.length) {
                window.updateDailyTaskStatus('请至少勾选一项活动', false);
                return;
            }
            const unresolved = steps.find(step => unresolvedActivityReports.has(step.reportLabel));
            if (unresolved) {
                window.updateDailyTaskStatus(unresolved.label + ' 上次的回执尚未返回，请等待回执或重开界面', false);
                return;
            }
            if (!window.chrome || !window.chrome.webview || !window.chrome.webview.postMessage) {
                window.updateDailyTaskStatus('当前环境无法提交活动请求', false);
                return;
            }
            dailyActivityBatch = { steps, index: 0, reports: [], timer: null };
            dispatchDailyActivityStep(dailyActivityBatch);
        };

        // 一键完成试炼活动
        window.completeTrialTasks = function() {
            if (window.isDailyTaskRunning) return;

            // 只收集试炼相关的任务
            var flags = 0;
            var trialNames = [];
            if (document.getElementById('daily-fire-wind').checked) {
                flags |= 0x200;
                trialNames.push('火风试炼');
            }
            if (document.getElementById('daily-fire').checked) {
                flags |= 0x400;
                trialNames.push('火焰试炼');
            }
            if (document.getElementById('daily-storm').checked) {
                flags |= 0x800;
                trialNames.push('风暴试炼');
            }

            if (flags === 0) {
                window.updateDailyTaskStatus('请至少勾选一项试炼活动', false);
                window.updateHelperText('请至少勾选一项试炼活动');
                return;
            }

            window.updateDailyTaskStatus('正在执行 ' + trialNames.join('、') + '...', true);
            window.updateHelperText('正在执行 ' + trialNames.join('、') + '...');

            // 发送到C++端
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({
                    type: 'daily_tasks',
                    flags: flags
                });
            }
        };

        // 玄塔功能 - 一键跑塔（易语言风格，盲投20次）
        window.oneKeyXuantta = function() {
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage(JSON.stringify({
                    action: 'one_key_xuantta'
                }));
            }
        };

        // 玄塔功能 - 购买18个骰子
        window.buyDice18 = function() {
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage(JSON.stringify({
                    action: 'buy_dice_18'
                }));
            }
        };

        // 双台谷刷级 - 查询妖怪数据
        window.queryShuangTai = function() {
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage(JSON.stringify({
                    action: 'query_shuangtai'
                }));
            }
        };

        // 双台谷刷级 - 一键启动
        window.startShuangTai = function() {
            var blockBattleCb = document.getElementById('shuangtai-block-battle');
            var blockBattle = blockBattleCb ? blockBattleCb.checked : false;
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage(JSON.stringify({
                    action: 'start_shuangtai',
                    blockBattle: blockBattle
                }));
                // 更新按钮状态
                var startBtn = document.getElementById('start-shuangtai');
                var stopBtn = document.getElementById('stop-shuangtai');
                if (startBtn) startBtn.disabled = true;
                if (stopBtn) stopBtn.disabled = false;
            }
        };

        // 双台谷刷级 - 停止
        window.stopShuangTai = function() {
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage(JSON.stringify({
                    action: 'stop_shuangtai'
                }));
                // 更新按钮状态
                var startBtn = document.getElementById('start-shuangtai');
                var stopBtn = document.getElementById('stop-shuangtai');
                if (startBtn) startBtn.disabled = false;
                if (stopBtn) stopBtn.disabled = true;
            }
        };

        // 双台谷刷级 - 更新妖怪和技能下拉框
        window.updateShuangTaiUI = function(petName, skillName, petCount, canStart) {
            var petSelect = document.getElementById('shuangtai-pet');
            var skillSelect = document.getElementById('shuangtai-skill');
            var startBtn = document.getElementById('start-shuangtai');
            var stopBtn = document.getElementById('stop-shuangtai');

            if (petSelect) {
                petSelect.innerHTML = '<option value="">' + petName + '</option>';
                petSelect.disabled = false;
            }
            if (skillSelect) {
                skillSelect.innerHTML = '<option value="">' + skillName + '</option>';
                skillSelect.disabled = false;
            }
            if (startBtn) {
                startBtn.disabled = !canStart;
            }
            if (stopBtn) {
                stopBtn.disabled = true;  // 初始状态停止按钮禁用
            }
        };

        // 主线任务清单由 native 侧从 taskinfo/taskprop 配方推送（PushStoryTaskDefinitionToUi）。
        // 这里只保留一个空占位，避免 native 尚未推送时面板报错。
        window.huangchengWeijiTaskDefs = [];

        window.setHuangchengWeijiTaskDefs = function(defs) {
            if (!defs || !defs.length) {
                return;
            }
            window.huangchengWeijiTaskDefs = defs;
            renderHuangchengWeijiTasks();
        };

        window.huangchengWeijiState = {
            hideCompleted: true,
            isRunning: false,
            activeGroup: '',
            selectedMap: {},
            acceptedMap: {},
            completedMap: {}
        };

        function countMapValues(map) {
            var count = 0;
            for (var key in map) {
                if (Object.prototype.hasOwnProperty.call(map, key) && map[key]) {
                    count++;
                }
            }
            return count;
        }

        function escapeHtml(text) {
            return String(text)
                .replace(/&/g, '&amp;')
                .replace(/</g, '&lt;')
                .replace(/>/g, '&gt;')
                .replace(/"/g, '&quot;')
                .replace(/'/g, '&#39;');
        }

        // 配方按子任务顺序推送，同一 taskName 即一个任务系列（皇城危机 / 魔晶战记 …）。
        function collectHuangchengWeijiGroups() {
            var groups = [];
            var byName = {};
            for (var i = 0; i < window.huangchengWeijiTaskDefs.length; i++) {
                var task = window.huangchengWeijiTaskDefs[i];
                var name = task.taskName || '未分类';
                if (!byName[name]) {
                    byName[name] = { name: name, taskId: task.taskId, items: [] };
                    groups.push(byName[name]);
                }
                byName[name].items.push(task);
            }
            return groups;
        }

        function countGroupDone(group) {
            var state = window.huangchengWeijiState;
            var done = 0;
            for (var i = 0; i < group.items.length; i++) {
                if (state.completedMap[String(group.items[i].subtaskId)]) {
                    done++;
                }
            }
            return done;
        }

        // 当前系列：优先用用户点选的；否则落在第一个还有未完成子任务的系列。
        function pickActiveHuangchengGroup(groups) {
            var state = window.huangchengWeijiState;
            for (var i = 0; i < groups.length; i++) {
                if (groups[i].name === state.activeGroup) {
                    return groups[i];
                }
            }
            for (var j = 0; j < groups.length; j++) {
                if (countGroupDone(groups[j]) < groups[j].items.length) {
                    return groups[j];
                }
            }
            return groups.length ? groups[0] : null;
        }

        function renderHuangchengWeijiGroups(groups, active) {
            var groupEl = document.getElementById('huangcheng-weiji-groups');
            if (!groupEl) {
                return;
            }
            var html = '';
            for (var i = 0; i < groups.length; i++) {
                var group = groups[i];
                html += '<button class="hw-group' + (group === active ? ' active' : '') +
                        '" onclick="window.selectHuangchengWeijiGroup(' + i + ')">' +
                        escapeHtml(group.name) +
                        '<span class="hw-group-count">' + countGroupDone(group) + '/' + group.items.length + '</span>' +
                        '</button>';
            }
            groupEl.innerHTML = html;
        }

        function renderHuangchengWeijiTasks() {
            var groups = collectHuangchengWeijiGroups();
            window.huangchengWeijiGroups = groups;
            var state = window.huangchengWeijiState;
            var hideCompleted = state.hideCompleted !== false;
            var active = pickActiveHuangchengGroup(groups);
            if (active) {
                state.activeGroup = active.name;
            }
            renderHuangchengWeijiGroups(groups, active);

            var taskEl = document.getElementById('huangcheng-weiji-tasks');
            var summaryEl = document.getElementById('huangcheng-weiji-summary');
            if (!taskEl) {
                return;
            }

            var total = window.huangchengWeijiTaskDefs.length;
            var completedCount = 0;
            var acceptedCount = 0;
            var selectedCount = 0;
            for (var i = 0; i < total; i++) {
                var key = String(window.huangchengWeijiTaskDefs[i].subtaskId);
                if (state.completedMap[key]) completedCount++;
                if (state.acceptedMap[key]) acceptedCount++;
                if (state.selectedMap[key]) selectedCount++;
            }

            var html = '';
            if (active) {
                for (var t = 0; t < active.items.length; t++) {
                    var task = active.items[t];
                    var taskKey = String(task.subtaskId);
                    var isCompleted = !!state.completedMap[taskKey];
                    var isAccepted = !!state.acceptedMap[taskKey];
                    var isSelected = !!state.selectedMap[taskKey];
                    if (hideCompleted && isCompleted) {
                        continue;
                    }
                    var statusText = isCompleted ? '已完成' : (isAccepted ? '进行中' : '待执行');
                    var tip = task.subtaskId + ' · ' + (task.sceneName || '') + ' · ' + statusText;
                    html += '<label class="hw-task' + (isCompleted ? ' hw-done' : '') +
                            (isAccepted ? ' hw-accepted' : '') + '" title="' + escapeHtml(tip) + '">' +
                            '<input type="checkbox" ' + (isSelected ? 'checked' : '') +
                            (isCompleted ? ' disabled' : '') +
                            ' onchange="window.setHuangchengWeijiSelection(' + task.subtaskId + ', this.checked)">' +
                            '<span>' + escapeHtml(task.name || taskKey) + '</span>' +
                            '</label>';
                }
            }
            if (!html) {
                html = '<div style="font-size: 9.5px; color: var(--color-text-tertiary); padding: 4px;">' +
                       (active ? '该系列已全部完成' : '正在加载主线任务列表...') + '</div>';
            }
            taskEl.innerHTML = html;

            if (summaryEl) {
                summaryEl.textContent = '已完成: ' + completedCount + ' / ' + total +
                    '，已接: ' + acceptedCount + '，已勾选: ' + selectedCount;
            }
            updateHuangchengWeijiButtons();
        }

        function updateHuangchengWeijiButtons() {
            var state = window.huangchengWeijiState;
            var startBtn = document.getElementById('start-huangcheng-weiji');
            if (startBtn) {
                startBtn.disabled = state.isRunning || countMapValues(state.selectedMap) === 0;
                startBtn.textContent = state.isRunning ? '执行中...' : '完成所选';
            }
            var stopBtn = document.getElementById('stop-huangcheng-weiji');
            if (stopBtn) {
                stopBtn.disabled = !state.isRunning;
            }
        }

        window.selectHuangchengWeijiGroup = function(index) {
            var groups = window.huangchengWeijiGroups || [];
            if (index < 0 || index >= groups.length) {
                return;
            }
            window.huangchengWeijiState.activeGroup = groups[index].name;
            renderHuangchengWeijiTasks();
        };

        window.setHuangchengWeijiSelection = function(subtaskId, checked) {
            var state = window.huangchengWeijiState;
            if (!state) {
                return;
            }
            var key = String(subtaskId);
            if (checked) {
                state.selectedMap[key] = true;
            } else {
                delete state.selectedMap[key];
            }
            renderHuangchengWeijiTasks();
        };

        window.selectAllHuangchengWeiji = function() {
            var state = window.huangchengWeijiState;
            var groups = window.huangchengWeijiGroups || [];
            var active = null;
            for (var i = 0; i < groups.length; i++) {
                if (groups[i].name === state.activeGroup) {
                    active = groups[i];
                    break;
                }
            }
            if (!active) {
                return;
            }
            for (var j = 0; j < active.items.length; j++) {
                var key = String(active.items[j].subtaskId);
                if (!state.completedMap[key]) {
                    state.selectedMap[key] = true;
                }
            }
            renderHuangchengWeijiTasks();
        };

        window.clearHuangchengWeijiSelection = function() {
            var state = window.huangchengWeijiState;
            if (!state) {
                return;
            }
            state.selectedMap = {};
            renderHuangchengWeijiTasks();
        };

        window.toggleHuangchengWeijiHideCompleted = function(enabled) {
            var state = window.huangchengWeijiState;
            if (!state) {
                return;
            }
            state.hideCompleted = !!enabled;
            renderHuangchengWeijiTasks();
        };

        // USER_TASK_LIST 一次只回一个任务组，进度按组累加，不覆盖其它系列的结果。
        window.updateHuangchengWeijiProgress = function(payload) {
            var state = window.huangchengWeijiState;
            if (!state || !payload) {
                return;
            }
            var accepted = payload.acceptedSubtaskIds || [];
            var finished = payload.finishedSubtaskIds || [];
            for (var i = 0; i < accepted.length; i++) {
                state.acceptedMap[String(accepted[i])] = true;
            }
            for (var j = 0; j < finished.length; j++) {
                var key = String(finished[j]);
                state.completedMap[key] = true;
                delete state.selectedMap[key];
            }
            renderHuangchengWeijiTasks();
        };

        window.updateHuangchengWeijiStatus = function(text, isRunning) {
            var state = window.huangchengWeijiState;
            if (state) {
                state.isRunning = !!isRunning;
            }
            var statusEl = document.getElementById('huangcheng-weiji-status');
            if (statusEl) {
                statusEl.textContent = text;
                statusEl.style.color = isRunning ? 'var(--color-primary)' : 'var(--color-text-secondary)';
            }
            updateHuangchengWeijiButtons();
        };

        window.refreshHuangchengWeijiTaskProgress = function() {
            if (!(window.chrome && window.chrome.webview)) {
                return;
            }
            // 按当前系列的 taskId 查询，否则刷新拿不到该组进度。
            var state = window.huangchengWeijiState;
            var groups = (window.huangchengWeijiGroups && window.huangchengWeijiGroups.length)
                ? window.huangchengWeijiGroups
                : collectHuangchengWeijiGroups();
            var taskId = 2001000;
            for (var i = 0; i < groups.length; i++) {
                if (groups[i].name === state.activeGroup && groups[i].taskId) {
                    taskId = groups[i].taskId;
                    break;
                }
            }
            window.chrome.webview.postMessage({
                type: 'query_huangcheng_weiji_task_progress',
                task_id: taskId
            });
        };

        window.startHuangchengWeijiTask = function() {
            var state = window.huangchengWeijiState;
            if (!state) {
                return;
            }

            var selectedIds = [];
            for (var key in state.selectedMap) {
                if (Object.prototype.hasOwnProperty.call(state.selectedMap, key) && state.selectedMap[key]) {
                    selectedIds.push(parseInt(key, 10));
                }
            }
            selectedIds.sort(function(a, b) { return a - b; });

            if (selectedIds.length === 0) {
                window.updateHelperText('请先勾选要完成的子任务');
                return;
            }

            window.updateHuangchengWeijiStatus('正在同步主线任务进度...', true);
            window.updateHelperText('正在同步主线任务进度...');

            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({
                    type: 'start_huangcheng_weiji_task',
                    task_id: 2001000,
                    subtask_ids: selectedIds
                });
            }
        };

        window.stopHuangchengWeijiTask = function() {
            window.updateHuangchengWeijiStatus('正在停止主线任务...', true);
            window.updateHelperText('正在停止主线任务...');
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({
                    type: 'stop_huangcheng_weiji_task'
                });
            }
        };

        window.updateTaskZoneStatus = function(text, isRunning) {
            var statusEl = document.getElementById('task-zone-status');
            if (statusEl) {
                statusEl.textContent = text;
                statusEl.style.color = isRunning ? 'var(--color-primary)' : 'var(--color-text-secondary)';
            }
            window.isTaskZoneRunning = isRunning;

            var startBtn = document.getElementById('start-task-zone');
            var stopBtn = document.getElementById('stop-task-zone');
            if (startBtn) {
                startBtn.disabled = isRunning;
                startBtn.textContent = isRunning ? '执行中...' : '开始';
            }
            if (stopBtn) {
                stopBtn.disabled = !isRunning;
                stopBtn.textContent = '停止';
            }
        };

        window.startTaskZone = function() {
            if (window.isTaskZoneRunning) return;

            window.updateTaskZoneStatus('正在执行任务区，请勿操作...', true);
            window.updateHelperText('正在执行任务区，请勿操作...');

            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({
                    type: 'task_zone'
                });
            }
        };

        window.stopTaskZone = function() {
            if (!window.isTaskZoneRunning) return;

            window.updateHelperText('正在停止任务区...');
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({
                    type: 'stop_task_zone'
                });
            }
        };

        // ====================================================================
        // 最新活动：勾选式批量执行（与材料采集同一交互模型）
        // 剩余次数由 C++ 侧通过 window.updateActivityCounts 回填；次数为 0
        // 时自动禁用该行，避免无效操作。
        // ====================================================================
        window.actLatestIds = [678, 889, 705, 782, 885, 808, 883, 762];
        // 缺少自动结算/扫荡依据的活动仅展示次数，不能加入执行队列。
        window.actLatestReadOnlyIds = [678];

        // C++ 回填各活动剩余次数：{ "717": 3, "822": 0, ... }
        // 值为负数或 null 表示未知，显示“--”；只读活动始终禁用勾选。
        window.updateActivityCounts = function(counts) {
            if (!counts) return;
            window.actLatestCounts = window.actLatestCounts || {};
            window.actLatestIds.forEach(function(id) {
                var raw = counts[id];
                if (raw === undefined) raw = counts[String(id)];
                if (raw === undefined) return;
                window.actLatestCounts[id] = raw;
                window.applyActivityCount(id, raw);
            });
        };

        window.applyActivityCount = function(id, raw) {
            var countEl = document.getElementById('act-count-' + id);
            var rowEl = document.getElementById('act-row-' + id);
            var pickEl = document.getElementById('act-check-' + id);
            if (!countEl || !rowEl) return;
            var readOnly = window.actLatestReadOnlyIds.indexOf(Number(id)) !== -1;
            if (readOnly && pickEl) { pickEl.checked = false; pickEl.disabled = true; }

            var n = (raw === null || raw === undefined) ? null : Number(raw);
            if (n === null || isNaN(n) || n < 0) {
                // 未知：显示占位；仅可自动执行的活动保持可勾选
                countEl.textContent = '--';
                countEl.className = 'act-item-count act-count-unknown';
                rowEl.classList.toggle('act-disabled', readOnly);
                if (pickEl) pickEl.disabled = readOnly;
                return;
            }

            countEl.textContent = '剩 ' + n;
            if (n <= 0) {
                countEl.className = 'act-item-count act-count-zero';
                rowEl.classList.add('act-disabled');
                if (pickEl) { pickEl.checked = false; pickEl.disabled = true; }
            } else {
                countEl.className = 'act-item-count';
                rowEl.classList.toggle('act-disabled', readOnly);
                if (pickEl) pickEl.disabled = readOnly;
            }
        };

        // 全选 / 全不选（跳过已禁用的行）
        window.selectAllActivities = function(checked) {
            window.actLatestIds.forEach(function(id) {
                var pickEl = document.getElementById('act-check-' + id);
                if (pickEl && !pickEl.disabled && window.actLatestReadOnlyIds.indexOf(id) === -1) pickEl.checked = checked;
            });
        };

        // 请求刷新各活动剩余次数（C++ 侧逐个查询活动信息后回填）
        window.refreshActivityCounts = function() {
            window.updateHelperText('正在获取活动剩余次数...');
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage(JSON.stringify({
                    action: 'refresh_activity_counts'
                }));
            }
        };

        // 一键执行所勾选的活动：整批交给 C++ 单线程顺序执行。
        // 每个活动会在 C++ 侧循环到次数耗尽，并在每轮结束自动回填剩余次数，
        // 因此这里只下发一次，不再逐个 setTimeout。
        window.runSelectedActivities = function() {
            var picked = [];
            window.actLatestIds.forEach(function(id) {
                var pickEl = document.getElementById('act-check-' + id);
                if (pickEl && pickEl.checked && !pickEl.disabled && window.actLatestReadOnlyIds.indexOf(id) === -1) picked.push(id);
            });

            if (picked.length === 0) {
                window.updateHelperText('请至少勾选一个活动');
                return;
            }

            if (!(window.chrome && window.chrome.webview)) return;

            window.updateHelperText('开始执行 ' + picked.length + ' 个活动（顺序执行，直到次数用完）...');
            window.chrome.webview.postMessage(JSON.stringify({
                action: 'one_key_latest_batch',
                activity_ids: picked
            }));
        };

        // 停止最新活动一键执行
        window.stopSelectedActivities = function() {
            window.updateHelperText('正在停止最新活动...');
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage(JSON.stringify({
                    action: 'stop_latest_activities'
                }));
            }
        };

        window.heavenFuruiRunning = false;

        // 福瑞宝箱 - 开始
        window.startHeavenFurui = function() {
            if (window.heavenFuruiRunning) return;

            var maxBoxes = parseInt(document.getElementById('heaven-furui-max').value) || 30;
            if (maxBoxes < 1) maxBoxes = 1;
            if (maxBoxes > 30) maxBoxes = 30;
            document.getElementById('heaven-furui-max').value = maxBoxes;
            document.getElementById('heaven-furui-target').textContent = maxBoxes;
            document.getElementById('heaven-furui-count').textContent = '0';

            window.heavenFuruiRunning = true;

            // 更新按钮状态
            document.getElementById('start-heaven-furui').disabled = true;
            document.getElementById('stop-heaven-furui').disabled = false;

            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage(JSON.stringify({
                    action: 'start_heaven_furui',
                    maxBoxes: maxBoxes
                }));
            }
        };

        // 福瑞宝箱 - 停止
        window.stopHeavenFurui = function() {
            if (!window.heavenFuruiRunning) return;

            window.heavenFuruiRunning = false;

            // 更新按钮状态
            document.getElementById('start-heaven-furui').disabled = false;
            document.getElementById('stop-heaven-furui').disabled = true;

            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage(JSON.stringify({
                    action: 'stop_heaven_furui'
                }));
            }
        };

        // 福瑞宝箱 - 更新进度（C++调用）
        window.updateHeavenFuruiProgress = function(current, total) {
            document.getElementById('heaven-furui-count').textContent = current;
            document.getElementById('heaven-furui-target').textContent = total;
        };

        // 福瑞宝箱 - 完成（C++调用）
        window.onHeavenFuruiComplete = function() {
            window.heavenFuruiRunning = false;
            document.getElementById('start-heaven-furui').disabled = false;
            document.getElementById('stop-heaven-furui').disabled = true;
        };

        // 坐骑大赛 - 一键完成
        window.oneKeyHorseCompetition = function() {
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage(JSON.stringify({
                    action: 'one_key_horse_competition'
                }));
            }
        };

        window.stopHorseCompetition = function() {
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage(JSON.stringify({
                    action: 'stop_horse_competition'
                }));
            }
        };


        window.updateHorseCompetitionPoints = function(points) {
            var pointsEl = document.getElementById('horse-competition-points');
            if (pointsEl) {
                pointsEl.textContent = points;
            }
        };

        // 原生生命周期显式传入 phase；文案仅展示，不参与状态判断。
        window.updateHorseCompetitionStatus = function(text, phase) {
            var statusEl = document.getElementById('horse-competition-status');
            if (statusEl) {
                statusEl.textContent = text;
                var active = (phase === 'running' || phase === 'waiting' || phase === 'stopping');
                statusEl.dataset.phase = phase;
                statusEl.style.color = active
                    ? 'var(--color-text-primary)'
                    : 'var(--color-text-tertiary)';
            }
        };

        // 跳舞大赛 - 计数器
        window.danceGameData = {
            completedCount: 0,  // 已完成次数
            maxCount: 3         // 最大次数
        };

        // 一键跳舞
        window.completeDanceTasks = function() {
            if (window.isDailyTaskRunning) return;

            if (!document.getElementById('daily-dance').checked) {
                window.updateDailyTaskStatus('请勾选自动跳舞', false);
                return;
            }

            // 重置计数，每次点击都从0开始
            window.danceGameData.completedCount = 0;
            var el = document.getElementById('dance-count');
            if (el) {
                el.textContent = '0';
            }

            window.updateDailyTaskStatus('正在执行跳舞大赛...', true);
            window.updateHelperText('正在执行跳舞大赛...');

            // 发送到C++端
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({
                    type: 'daily_tasks',
                    flags: 0x100  // 跳舞大赛
                });
            }
        };

        // 更新跳舞次数显示
        window.updateDanceCount = function(count) {
            window.danceGameData.completedCount = count;
            var el = document.getElementById('dance-count');
            if (el) {
                el.textContent = count;
            }
        };

        // 一键采集功能
        window.selectAllCollect = function(checked) {
            for (var i = 0; i < 16; i++) {
                var checkbox = document.getElementById('collect-' + i);
                if (checkbox) {
                    checkbox.checked = checked;
                }
            }
        };

        window.startOneKeyCollect = function() {
            // 收集选中的采集物品
            var flags = 0;
            for (var i = 0; i < 16; i++) {
                var checkbox = document.getElementById('collect-' + i);
                if (checkbox && checkbox.checked) {
                    flags |= (1 << i);
                }
            }

            if (flags === 0) {
                window.updateHelperText('请至少勾选一项采集物品');
                return;
            }

            window.updateHelperText('开始一键采集...');

            // 发送到C++端
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage({
                    type: 'one_key_collect',
                    flags: flags
                });
            }
        };

        // 跳舞完成回调 - 计数由服务器响应更新，这里只更新状态提示
        window.onDanceComplete = function() {
            // 计数已由 updateDanceCount 更新（从服务器响应获取）
            var count = window.danceGameData.completedCount;

            if (count >= window.danceGameData.maxCount) {
                window.updateDailyTaskStatus('跳舞大赛已完成全部3次', false);
                window.updateHelperText('跳舞大赛已完成全部3次');
            } else {
                window.updateDailyTaskStatus('跳舞完成，已完成 ' + count + '/3 次', false);
                window.updateHelperText('跳舞完成，已完成 ' + count + '/3 次');
            }
        };
