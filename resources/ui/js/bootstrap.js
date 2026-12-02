        // 绑定所有按钮事件
        document.addEventListener('DOMContentLoaded', function() {
            // 标题栏拖拽功能
            var titleBar = document.querySelector('.title-bar');
            if (titleBar) {
                titleBar.addEventListener('mousedown', function(e) {
                    // 检查是否点击在控制按钮上
                    if (e.target.closest('.title-bar-button')) {
                        return; // 不处理控制按钮区域的拖拽
                    }
                    // 发送拖拽消息
                    window.chrome.webview.postMessage({ type: 'window-drag' });
                });
            }

            // 标题栏按钮事件
            var btnMinimize = document.getElementById('btn-minimize');
            if (btnMinimize) {
                btnMinimize.addEventListener('click', function() {
                    window.chrome.webview.postMessage({ type: 'window-minimize' });
                });
            }

            var btnClose = document.getElementById('btn-close');
            if (btnClose) {
                btnClose.addEventListener('click', function() {
                    window.chrome.webview.postMessage({ type: 'window-close' });
                });
            }

            // 日常活动按钮
            var completeBtn = document.getElementById('complete-daily-tasks');
            if (completeBtn) {
                completeBtn.addEventListener('click', window.completeDailyTasks);
            }
            var trialBtn = document.getElementById('complete-trial-tasks');
            if (trialBtn) {
                trialBtn.addEventListener('click', window.completeTrialTasks);
            }
            var danceBtn = document.getElementById('complete-dance-tasks');
            if (danceBtn) {
                danceBtn.addEventListener('click', window.completeDanceTasks);
            }
            var activityBtn = document.getElementById('complete-activity-tasks');
            if (activityBtn) {
                activityBtn.addEventListener('click', window.completeActivityTasks);
            }
            var startTaskZoneBtn = document.getElementById('start-task-zone');
            if (startTaskZoneBtn) {
                startTaskZoneBtn.addEventListener('click', window.startTaskZone);
            }
            var stopTaskZoneBtn = document.getElementById('stop-task-zone');
            if (stopTaskZoneBtn) {
                stopTaskZoneBtn.addEventListener('click', window.stopTaskZone);
            }
            var huangchengHideCompleted = document.getElementById('huangcheng-hide-completed');
            if (huangchengHideCompleted) {
                huangchengHideCompleted.addEventListener('change', function() {
                    window.toggleHuangchengWeijiHideCompleted(this.checked);
                });
            }
            var refreshHuangchengBtn = document.getElementById('refresh-huangcheng-weiji');
            if (refreshHuangchengBtn) {
                refreshHuangchengBtn.addEventListener('click', window.refreshHuangchengWeijiTaskProgress);
            }
            var selectAllHuangchengBtn = document.getElementById('select-all-huangcheng-weiji');
            if (selectAllHuangchengBtn) {
                selectAllHuangchengBtn.addEventListener('click', window.selectAllHuangchengWeiji);
            }
            var clearHuangchengBtn = document.getElementById('clear-huangcheng-weiji');
            if (clearHuangchengBtn) {
                clearHuangchengBtn.addEventListener('click', window.clearHuangchengWeijiSelection);
            }
            var startHuangchengBtn = document.getElementById('start-huangcheng-weiji');
            if (startHuangchengBtn) {
                startHuangchengBtn.addEventListener('click', window.startHuangchengWeijiTask);
            }
            var stopHuangchengBtn = document.getElementById('stop-huangcheng-weiji');
            if (stopHuangchengBtn) {
                stopHuangchengBtn.addEventListener('click', window.stopHuangchengWeijiTask);
            }
            var xuanttaBtn = document.getElementById('one-key-xuantta');
            if (xuanttaBtn) {
                xuanttaBtn.addEventListener('click', window.oneKeyXuantta);
            }
            var buyDice18Btn = document.getElementById('buy-dice-18');
            if (buyDice18Btn) {
                buyDice18Btn.addEventListener('click', window.buyDice18);
            }
            var startShuangTaiBtn = document.getElementById('start-shuangtai');
            if (startShuangTaiBtn) {
                startShuangTaiBtn.addEventListener('click', window.startShuangTai);
            }
            var queryShuangTaiBtn = document.getElementById('query-shuangtai');
            if (queryShuangTaiBtn) {
                queryShuangTaiBtn.addEventListener('click', window.queryShuangTai);
            }
            var stopShuangTaiBtn = document.getElementById('stop-shuangtai');
            if (stopShuangTaiBtn) {
                stopShuangTaiBtn.addEventListener('click', window.stopShuangTai);
            }
            var startHeavenFuruiBtn = document.getElementById('start-heaven-furui');
            if (startHeavenFuruiBtn) {
                startHeavenFuruiBtn.addEventListener('click', window.startHeavenFurui);
            }
            var stopHeavenFuruiBtn = document.getElementById('stop-heaven-furui');
            if (stopHeavenFuruiBtn) {
                stopHeavenFuruiBtn.addEventListener('click', window.stopHeavenFurui);
            }
            var horseCompetitionBtn = document.getElementById('one-key-horse-competition');
            if (horseCompetitionBtn) {
                horseCompetitionBtn.addEventListener('click', window.oneKeyHorseCompetition);
            }
            var stopHorseCompetitionBtn = document.getElementById('stop-horse-competition');
            if (stopHorseCompetitionBtn) {
                stopHorseCompetitionBtn.addEventListener('click', window.stopHorseCompetition);
            }
            if (typeof window.renderHuangchengWeijiTasks === 'function') {
                window.renderHuangchengWeijiTasks();
            }
        });


        window.applyLingyuSort = function() {
            if (!window.currentLingyuData || !window.currentLingyuData.items) return;

            const attr = document.getElementById('lingyu-sort-attr').value;
            // 默认按从高到低排序，如果用户想要更多选项后续可以再加
            const order = 'desc';

            let sortedItems = [...window.currentLingyuData.items];

            if (attr !== 'none') {
                sortedItems.sort((a, b) => {
                    const valA = (a.nativeList.find(n => n.nativeName === attr) || {nativeValue: 0}).nativeValue;
                    const valB = (b.nativeList.find(n => n.nativeName === attr) || {nativeValue: 0}).nativeValue;
                    return order === 'desc' ? valB - valA : valA - valB;
                });
            }

            window.renderLingyuList(sortedItems);
        };
